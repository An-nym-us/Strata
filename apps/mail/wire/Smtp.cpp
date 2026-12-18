// Handing letters to a mail server. See Smtp.h.
#include "Smtp.h"

#include "Mime.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace Mail::Wire
{

	bool IsAddress(std::string_view Text)
	{
		const size_t At = Text.rfind('@');
		return At != std::string_view::npos && At > 0 && At + 1 < Text.size() && Text.size() <= 254 && std::none_of(Text.begin(), Text.end(), [](char One)
		{ return IsControl(One) || One == ' ' || One == '<' || One == '>' || One == ',' || One == ';' || One == '"'; });
	}

	std::string PermissionText(const FLogin& Login)
	{
		return ToBase64("user=" + Login.User + "\x01" + "auth=Bearer " + Login.Token + "\x01\x01");
	}

	FSmtp::FSmtp(const FServerAddress& Address, const FLogin& Login, std::chrono::milliseconds InAnswerTime)
		: Connection(Address), AnswerTime(InAnswerTime)
	{
		const FAnswer Hello = Read();
		if (Hello.Code != 220)
		{
			throw FWireError(ETrouble::Later, "The mail server does not take letters now: " + Hello.Text);
		}
		Greet();
		if (Address.Safety == ESafety::StartTls)
		{
			Require("STARTTLS", 2);
			Connection.Encrypt();
			Greet(); // what it offered before counts for nothing
		}
		if (!Login.User.empty())
		{
			LogIn(Login);
		}
	}

	FSmtp::~FSmtp()
	{
		try
		{
			Connection.Write("QUIT\r\n");
		}
		catch (const FWireError&)
		{
			// untested: it was gone already, which is what was wanted
		}
	}

	FSmtp::FAnswer FSmtp::Read()
	{
		Connection.ReadUntil(std::chrono::steady_clock::now() + AnswerTime);
		FAnswer Out;
		for (int Lines = 0; Lines < 200; ++Lines)
		{
			const std::string Line = Connection.ReadLine(), Code = Line.substr(0, 3);
			if (Code.size() < 3 || !std::all_of(Code.begin(), Code.end(), [](unsigned char One)
			{ return std::isdigit(One) != 0; }))
			{
				break;
			}
			Out.Code = std::stoi(Code);
			Out.Text += (Out.Text.empty() ? "" : "\n") + (Line.size() > 4 ? Line.substr(4) : std::string());
			if (!Line.substr(3).starts_with('-'))
			{
				return Out;
			}
		}
		bLostStep = true;
		throw FWireError(ETrouble::ForGood, "What answers there is no mail server.");
	}

	FSmtp::FAnswer FSmtp::Ask(const std::string& Line)
	{
		Connection.Write(Line + "\r\n");
		return Read();
	}

	void FSmtp::RequireKind(const FAnswer& Answer, int Kind, ETrouble Refused)
	{
		if (Answer.Code / 100 != Kind)
		{
			throw FWireError(Answer.Code / 100 == 4 ? ETrouble::Later : Refused, "The mail server said: " + std::to_string(Answer.Code) + " " + Answer.Text);
		}
	}

	std::string FSmtp::Require(const std::string& Line, int Kind, ETrouble Refused)
	{
		const FAnswer Answer = Ask(Line);
		RequireKind(Answer, Kind, Refused);
		return Answer.Text;
	}

	// The name a mail program gives itself when it has none of its own: what this computer is called is nobody's business.
	void FSmtp::Greet()
	{
		std::string Said = Require("EHLO [127.0.0.1]", 2) + "\n";
		std::transform(Said.begin(), Said.end(), Said.begin(), [](unsigned char One)
		{ return static_cast<char>(std::toupper(One)); });
		Offers.clear();
		for (size_t At = 0, End = 0; (End = Said.find('\n', At)) != std::string::npos; At = End + 1)
		{
			const std::string Line = Said.substr(At, End - At);
			Offers.insert(Line);
			for (const std::string_view Way : {"PLAIN", "LOGIN", "XOAUTH2"})
			{
				if (Line.starts_with("AUTH") && Line.find(Way) != std::string::npos)
				{
					Offers.insert("AUTH " + std::string(Way));
				}
			}
		}
	}

	// review: a password is only ever sent on a connection nobody else can read
	void FSmtp::LogIn(const FLogin& Login)
	{
		if (!Connection.IsPrivate())
		{
			throw FWireError(ETrouble::ForGood, "A password is not sent over a connection that is not encrypted. Choose TLS or STARTTLS for this server.");
		}
		if (!Login.Token.empty())
		{
			FAnswer Answer = Ask("AUTH XOAUTH2 " + PermissionText(Login));
			if (Answer.Code == 334)
			{ // what is wrong comes as a question, and an empty line gets the refusal itself
				Answer = Ask("");
			}
			RequireKind(Answer, 2, ETrouble::Login);
		}
		else if (Offers.contains("AUTH PLAIN") || !Offers.contains("AUTH LOGIN"))
		{
			Require("AUTH PLAIN " + ToBase64(std::string(1, '\0') + Login.User + std::string(1, '\0') + Login.Password), 2, ETrouble::Login);
		}
		else
		{
			Require("AUTH LOGIN", 3, ETrouble::Login);
			Require(ToBase64(Login.User), 3, ETrouble::Login);
			Require(ToBase64(Login.Password), 2, ETrouble::Login);
		}
	}

	void FSmtp::Send(const std::string& From, const std::string& To, std::string_view Letter)
	{
		for (const std::string& One : {From, To})
		{
			if (!IsAddress(One))
			{
				throw FWireError(ETrouble::ForGood, "\"" + One + "\" is not an email address.");
			}
		}
		const bool bLetters = !IsPlain(From + To);
		if (bLetters && !Offers.contains("SMTPUTF8"))
		{
			throw FWireError(ETrouble::ForGood, "The mail server takes no addresses with letters like those in " + To + ".");
		}
		Require("RSET", 2);
		Require("MAIL FROM:<" + From + ">" + (bLetters ? " SMTPUTF8" : ""), 2);
		Require("RCPT TO:<" + To + ">", 2);
		Require("DATA", 3);
		// A line that begins with a dot would end the letter: it gets a second one, which the server takes off again.
		std::string Out;
		Out.reserve(Letter.size() + Letter.size() / 50);
		for (size_t At = 0; At < Letter.size();)
		{
			const size_t End = Letter.find('\n', At);
			const std::string_view Line = Letter.substr(At, End == std::string_view::npos ? End : End - At + 1);
			Out += Line.starts_with('.') ? "." : "";
			Out += Line;
			At += Line.size();
		}
		Connection.Write(Out + (Letter.ends_with("\r\n") ? "" : "\r\n"));
		FAnswer Answer;
		try
		{
			Answer = Ask(".");
		}
		catch (const FWireError& Problem)
		{
			throw FWireError(ETrouble::Unsure, Problem.what());
		}
		RequireKind(Answer, 2, ETrouble::ForGood);
	}

} // namespace Mail::Wire
