// Certificates by themselves, for every server of a database. See AcmeRenewal.h.
#ifdef _WIN32
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#endif
#include <httplib.h>

#include "server/AcmeRenewal.h"
#include "basics/Secrets.h"
#include "basics/Text.h"
#include "basics/Values.h"
#include "jobs/RunningJobs.h"
#include "records/Environment.h"
#include "server/Gate.h"
#include "server/HttpEdge.h"
#include "server/ServerCertificate.h"
#include "Strata/Host.h"

#include <algorithm>
#include <iostream>
#include <thread>

namespace Strata::Server
{
	namespace
	{
		using Core::Jobs::FSystemEnv;

		// What a sealed account key opens for: nothing else that is sealed opens as one, nor this as anything else.
		constexpr std::string_view AccountKeyPurpose = "certificate authority account key";
		// How long one server has the turn to ask, and how long an answer to a challenge is shown at the most.
		constexpr int64_t AskingMinutes = 15, ChallengeMinutes = 15;
		// After a failure none asks again for an hour, two after the second in a row, and so on up to a day: the authority
		// counts failures. When it says itself how long to wait, that counts, up to a month.
		constexpr int64_t FirstWaitMinutes = 60, LongestWaitMinutes = int64_t(24) * 60, LongestAskedWaitMinutes = int64_t(30) * 24 * 60;

		FDatetimeValue Later(FDatetimeValue From, int64_t Minutes)
		{
			return FDatetimeValue{From.Micros + Minutes * 60 * 1000000LL};
		}

		// Whether the certificate kept does for every name, and for long enough.
		bool KeptStillDoes(const Strata::FEnv& Env, const Acme::FAcmePlace& Place)
		{
			std::optional<Core::FCertificate> Kept;
			try
			{
				Kept = StoredCertificate(Env);
			}
			catch (const FError&) // sealed by a server with another key file: of no use here, so a new one is asked for
			{
				// untested: a second key file; the server then asks anew, as where none is kept
				return false;
			}
			// a new one when a third of its days is left, as Let's Encrypt advises: 30 of 90
			return Kept && !Core::IsOwnCertificate(Kept->Certificate) && Core::CertificateDaysLeft(Kept->Certificate) * 3 >= Core::CertificateLifetimeDays(Kept->Certificate) &&
			       std::all_of(Place.Names.begin(), Place.Names.end(), [&](const std::string& Name)
			{ return Core::IsCertificateFor(Kept->Certificate, Name); });
		}

		// The account record of the authority, made when there is none. Two servers that made one at the same time both
		// go on with the first.
		st_id AccountRecord(FSystemEnv& System, const Acme::FAcmePlace& Place)
		{
			// access: Strata's own records, which only the server reads and writes
			const FRecordset Model = System.Env["ir.acme.account"];
			const FDomain Which{{"directory", ST_EQ, Place.Directory}};
			if (Base::Search(Model, Which).IsEmpty())
			{
				Base::Create(Model, System.Env.Vals({{"directory", Place.Directory}, {"sealed_key", Core::SealSecret(AccountKeyPurpose, Acme::NewAcmeKey())}}));
				// untested: only makes short the moment in which two servers that start together both make one
				System.Env.Commit();
			}
			return Base::Search(Model, FDomain(Which).Limit(1)).Id();
		}

		// This server's turn to ask, with the account's key opened; none when the kept certificate still does, or another
		// server has the turn, or the last one failed within the hour.
		std::optional<Acme::FAccount> TakeTurn(const Acme::FAcmePlace& Place)
		{
			const FInside Inside;
			FSystemEnv System;
			if (KeptStillDoes(System.Env, Place))
			{
				return std::nullopt;
			}
			const st_id Id = AccountRecord(System, Place);
			Core::Owner(System.Env.Raw())->Store().LockRow("ir_acme_account", Id); // another server that asks waits here
			const FRecordset Account = System.Env["ir.acme.account"].Browse({Id}).Sudo();
			const FDatetimeValue Now = System.DatabaseNow();
			// untested (> as >=): the same microsecond
			if (Account.Get("asking_until").AsDatetime().Micros > Now.Micros)
			{
				return std::nullopt;
			}
			Base::Write(Account, System.Env.Vals({{"asking_until", Later(Now, AskingMinutes)}}));
			Acme::FAccount Out{Core::OpenSecret(AccountKeyPurpose, Account.Get("sealed_key").AsStr()), std::string(Account.Get("address").AsStr())};
			System.Env.Commit();
			return Out;
		}

		// Gives the turn back: with the certificate kept for every server, or with the reason it was not, and a rest.
		void EndTurn(const Acme::FAcmePlace& Place, const Acme::FAccount& Account, const std::optional<Core::FCertificate>& Got, const std::string& Problem, int64_t AskedSeconds)
		{
			const FInside Inside;
			FSystemEnv System;
			const FRecordset Record = Base::Search(System.Env["ir.acme.account"], FDomain{{"directory", ST_EQ, Place.Directory}}.Limit(1)).Sudo();
			const int64_t Failures = Got ? 0 : Record.Get("failures").AsInt() + 1;
			const FValue Until = Got ? FValue() : FValue(Later(System.DatabaseNow(), MinutesToWaitAfter(Failures, AskedSeconds)));
			Base::Write(Record, System.Env.Vals({{"address", Account.Address}, {"asking_until", Until}, {"last_problem", Problem}, {"failures", Failures}}));
			if (Got)
			{
				KeepCertificate(System.Env, *Got);
			}
			System.Env.Commit();
		}

		// The answers to the authority's challenges, where every server of the database finds them.
		class FChallengesInDatabase final : public Acme::IChallenges
		{
		public:
			void Publish(const std::string& Token, const std::string& Answer) override
			{
				const FInside Inside;
				FSystemEnv System;
				// access: Strata's own records, which only the server reads and writes
				Base::Create(System.Env["ir.acme.challenge"], System.Env.Vals({{"token", Token}, {"answer", Answer}, {"until", Later(System.DatabaseNow(), ChallengeMinutes)}}));
				System.Env.Commit();
			}

			// Takes away this one, and any left over from a server that stopped while the authority checked.
			void Withdraw(const std::string& Token) override
			{
				const FInside Inside;
				FSystemEnv System;
				Base::Unlink(Base::Search(System.Env["ir.acme.challenge"], FDomain{{"token", ST_EQ, Token}} || FDomain{{"until", ST_LT, System.DatabaseNow()}}));
				System.Env.Commit();
			}
		};

		// The name a request was sent to, without its port, lowercase.
		std::string NameAskedFor(const httplib::Request& Request)
		{
			const std::string Host = Request.get_header_value("Host");
			return Core::Lower(Host.substr(0, Host.find(':')));
		}
	} // namespace

	int64_t MinutesToWaitAfter(int64_t Failures, int64_t AskedSeconds)
	{
		const int64_t Doubled = std::min(FirstWaitMinutes << std::clamp<int64_t>(Failures - 1, 0, 10), LongestWaitMinutes);
		return std::max(Doubled, std::min((AskedSeconds + 59) / 60, LongestAskedWaitMinutes));
	}

	bool RenewByAcme(const Acme::FAcmePlace& Place)
	{
		std::optional<Acme::FAccount> Account = TakeTurn(Place);
		if (!Account)
		{
			return false;
		}
		FChallengesInDatabase Challenges;
		try
		{
			const Core::FCertificate Got = Acme::AskForCertificate(Place, *Account, Challenges);
			EndTurn(Place, *Account, Got, "", 0);
			std::cout << "a certificate for " << Core::NamesOfCertificateText(Got.Certificate) << " was given out by " << Place.Directory << "; its fingerprint (SHA-256) is\n  "
					  << Core::CertificateFingerprint(Got.Certificate) << std::endl;
			return true;
		}
		catch (const FError& Problem)
		{
			// untested: Pebble never says how long to wait; MinutesToWaitAfter is tested by itself
			const auto* const Refusal = dynamic_cast<const Acme::FAcmeRefusal*>(&Problem);
			EndTurn(Place, *Account, std::nullopt, Problem.what(), Refusal ? Refusal->Seconds : 0);
			Host::NoteForOperator("certificate", "acme", FLocText::Format(NSLOCTEXT("Server", "NoticeAcmeFailed", "No certificate could be had from {0}: {1}. Strata asks again later, after a longer wait each time."), Place.Directory, Problem.what()));
			throw;
		}
	}

	std::optional<std::string> ChallengeAnswer(const std::string& Token)
	{
		const FInside Inside;
		const FSystemEnv System;
		// access: what the authority is shown, which is no secret; only for a token asked about, and not after its time
		const FRecordset Found = Base::Search(System.Env["ir.acme.challenge"], FDomain{{"token", ST_EQ, Token}, {"until", ST_GE, System.DatabaseNow()}}.Limit(1));
		if (Found.IsEmpty())
		{
			return std::nullopt;
		}
		return std::string(Found.Get("answer").AsStr());
	}

	struct FChallengeServer::FImpl
	{
		httplib::Server Http;
		std::thread Thread;
		int Port = 0;
	};

	FChallengeServer::FChallengeServer()
		: Impl(std::make_unique<FImpl>())
	{
	}

	FChallengeServer::~FChallengeServer()
	{
		Stop();
	}

	bool FChallengeServer::Start(const std::string& Address, const Acme::FAcmePlace& Place, int HttpsPort, std::string& ErrorText)
	{
		httplib::Server& Http = Impl->Http;
		ListenAloneOn(Http);
		// untested (always so): httplib's own is the same; said so that it never depends on that
		Http.set_read_timeout(std::chrono::seconds(5));
		// No route takes a body: one of more than a byte is refused before it is read (0 would mean no limit at all).
		Http.set_payload_max_length(1);
		Http.Get(R"(/\.well-known/acme-challenge/([A-Za-z0-9_-]{1,128}))", [](const httplib::Request& Request, httplib::Response& Response)
		{
			const std::optional<std::string> Answer = ChallengeAnswer(Request.matches[1].str());
			Response.status = Answer ? 200 : 404;
			Response.set_content(Answer.value_or(""), "text/plain");
		});
		Http.Get(".*", [Names = Place.Names, HttpsPort](const httplib::Request& Request, httplib::Response& Response)
		{
			const std::string Name = NameAskedFor(Request);
			if (std::find(Names.begin(), Names.end(), Name) == Names.end())
			{ // only to where the certificate is for: this server sends nobody anywhere else
				Response.status = 404;
				return;
			}
			Response.set_redirect("https://" + Name + (HttpsPort == 443 ? "" : ":" + std::to_string(HttpsPort)) + "/", 301);
		});
		Http.set_exception_handler([](const httplib::Request&, httplib::Response& Response, const std::exception_ptr&) { // the database cannot be reached: the authority asks again later
			// untested: the database went away while the authority asked
			Response.status = 503;
		});
		const int Port = Place.ChallengePort;
		const int Bound = Port ? (Http.bind_to_port(Address, Port) ? Port : -1) : Http.bind_to_any_port(Address);
		if (Bound == -1)
		{
			ErrorText = "could not listen on " + Address + ":" + std::to_string(Port) + " for the certificate authority (acme_http_port): is another program using that port?";
			return false;
		}
		Impl->Port = Bound;
		Impl->Thread = std::thread([this]
		{ Impl->Http.listen_after_bind(); });
		return true;
	}

	int FChallengeServer::Port() const
	{
		return Impl->Port;
	}

	void FChallengeServer::Stop()
	{
		Impl->Http.stop();
		if (Impl->Thread.joinable())
		{
			Impl->Thread.join();
		}
	}
} // namespace Strata::Server
