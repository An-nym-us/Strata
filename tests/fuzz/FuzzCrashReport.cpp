// Fuzz target: the address of a Sentry server (ReadSentryAddress), the scrubber of error words (WithoutPersonalData),
// and the crash report file read again (ReportFromText) and written (ReportAsText).
#include "Fuzz.h"

#include <basics/Text.h>
#include <crashes/CrashReport.h>

STRATA_FUZZ_TARGET(CrashReport)
{
	using namespace Strata;
	const std::string Text(Input);
	try
	{
		const Crashes::FSentryPlace Place = Crashes::ReadSentryAddress(Text);
		Fuzz::Expect(Crashes::EnvelopePath(Place).find("/api/" + Place.Project + "/envelope/") != std::string::npos, "the envelope path does not name the project");
		Fuzz::Expect(Crashes::SentryAuthorization(Place).find("sentry_key=" + Place.PublicKey) != std::string::npos, "the authorization does not carry the public key");
	}
	catch (const FError&)
	{
	}
	const std::string Clean = Crashes::WithoutPersonalData(Text);
	Fuzz::Expect(Core::IsUtf8(Clean), "the scrubbed text is not UTF-8");
	size_t Characters = 0;
	for (char Character : Clean)
	{
		Characters += (static_cast<unsigned char>(Character) & 0xC0) != 0x80;
	}
	Fuzz::Expect(Characters <= 300, "the scrubbed text is longer than 300 characters");
	// Besides the ellipsis, the scrubbed text holds ASCII words only: no stop character and no other byte above 0x7F.
	bool bCleanWords = true;
	for (size_t At = 0; At < Clean.size() && bCleanWords;)
	{
		if (Clean.compare(At, 3, "\xE2\x80\xA6") == 0)
		{
			At += 3;
			continue;
		}
		const char Character = Clean[At];
		bCleanWords = static_cast<unsigned char>(Character) <= 0x7F && std::string_view("'\"`([{<=/\\@").find(Character) == std::string_view::npos;
		++At;
	}
	Fuzz::Expect(bCleanWords, "the scrubbed text holds a stop character or another non-ASCII byte");
	try
	{
		const Crashes::FCrashReport Report = Crashes::ReportFromText(Text);
		std::string Written;
		try
		{
			Written = Crashes::ReportAsText(Report);
		}
		catch (const FError&)
		{
		}
		if (!Written.empty())
		{
			try
			{
				const Crashes::FCrashReport Again = Crashes::ReportFromText(Written);
				Fuzz::Expect(Crashes::ReportAsText(Again) == Written, "ReportAsText does not write a read report the same way again");
			}
			catch (const FError& Problem)
			{
				Fuzz::Found(std::string("ReportFromText refused what ReportAsText wrote: ") + Problem.what());
			}
			const std::string Envelope = Crashes::EnvelopeOf(Report);
			Fuzz::Expect(Envelope.find("\"event_id\":\"" + Report.Id + "\"") != std::string::npos, "the envelope does not hold the event id");
			Fuzz::Expect(Envelope.find("\"length\":") != std::string::npos, "the envelope item has no length");
		}
	}
	catch (const FError&)
	{
	}
}
