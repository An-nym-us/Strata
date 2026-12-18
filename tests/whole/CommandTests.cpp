// strata itself, started as a person starts it: the commands that need no database of their own.
#include "databases/DatabasesWorld.h"

#include <fstream>
#include <iterator>

using namespace Strata;

namespace
{
	Core::FProgramResult RunStrata(const FStrings& Words)
	{
		return Core::RunToEnd(StrataProgram(), Words, {}, "", []
		{ return true; });
	}
	bool Says(const Core::FProgramResult& Result, const std::string& Text)
	{
		return std::ranges::any_of(Result.Lines, [&](const std::string& Line)
		{ return Has(Line, Text); });
	}
	std::string ReadTextFile(const std::filesystem::path& Path)
	{
		std::ifstream In(Path, std::ios::binary);
		return {std::istreambuf_iterator<char>(In), {}};
	}
	void WriteTextFile(const std::filesystem::path& Path, const std::string& Text)
	{
		std::ofstream Out(Path, std::ios::binary);
		Out << Text;
	}
	const std::string Apps = Core::Utf8Of(BuiltFolder() / "apps");
} // namespace

static const FArea GArea("commands", {}, []
{
	Run("commands: an app's texts are gathered and its models described without a database anywhere", []
	{
		const std::filesystem::path App = OwnTempPath("gather") / "contacts";
		std::filesystem::create_directories(App);
		std::ofstream(App / "app.json") << R"({"name": "contacts"})";
		CHECK_EQ(RunStrata({"gather", Core::Utf8Of(App), Apps}).Code, 0);
		std::ifstream In(App / "i18n" / "contacts.pot", std::ios::binary);
		CHECK(Has({std::istreambuf_iterator<char>(In), {}}, "msgid"));
		In.close();
		std::filesystem::remove_all(App.parent_path());
		const Core::FProgramResult Described = RunStrata({"describe", Apps, "contacts"});
		CHECK(Described.Code == 0 && Says(Described, "res.partner"));
	});
	Run("commands: apps check fails when the apps folder cannot be mounted", []
	{
		const std::filesystem::path Missing = OwnTempPath("missing_apps");
		const Core::FProgramResult Result = RunStrata({"apps", "check", Core::Utf8Of(Missing)});
		CHECK(Result.Code != 0);
		CHECK(!Says(Result, "no problems"));
		CHECK(Says(Result, "not mounted"));
	});
	Run("commands: gather leaves language files alone when a code folder cannot be read", []
	{
		const std::filesystem::path App = OwnTempPath("gather_missing") / "contacts";
		std::filesystem::create_directories(App / "i18n");
		WriteTextFile(App / "app.json", R"({"name": "contacts"})");
		const std::filesystem::path NotAFolder = App.parent_path() / "not_a_folder";
		WriteTextFile(NotAFolder, "not a folder");
		const std::string Po = "# keep me\nmsgctxt \"contacts,Kept\"\nmsgid \"Kept text\"\nmsgstr \"Texte garde\"\n";
		for (const std::filesystem::path& CodeFolder : {App.parent_path() / "no_such_code", NotAFolder})
		{
			WriteTextFile(App / "i18n" / "fr.po", Po);
			std::filesystem::remove(App / "i18n" / "contacts.pot");
			const Core::FProgramResult Result = RunStrata({"gather", Core::Utf8Of(App), Apps, Core::Utf8Of(CodeFolder)});
			CHECK(Result.Code != 0);
			CHECK(Says(Result, "cannot read the code folder"));
			CHECK_EQ(ReadTextFile(App / "i18n" / "fr.po"), Po);
			CHECK(!std::filesystem::exists(App / "i18n" / "contacts.pot"));
		}
		std::filesystem::remove_all(App.parent_path());
	});
	Run("commands: gather fails when it cannot write a language file", []
	{
		const std::filesystem::path App = OwnTempPath("gather_write") / "contacts";
		std::filesystem::create_directories(App / "i18n" / "fr.po");
		WriteTextFile(App / "app.json", R"({"name": "contacts"})");
		const Core::FProgramResult Result = RunStrata({"gather", Core::Utf8Of(App), Apps});
		CHECK(Result.Code != 0);
		CHECK(Says(Result, "could not write to"));
		CHECK(std::filesystem::is_directory(App / "i18n" / "fr.po"));
		std::filesystem::remove_all(App.parent_path());
	});
	Run("commands: gather keeps translator comments, flags, previous texts and obsolete entries", []
	{
		const std::filesystem::path App = OwnTempPath("gather_po") / "contacts";
		std::filesystem::create_directories(App / "i18n");
		WriteTextFile(App / "app.json", R"({"name": "contacts", "summary": "Contact details"})");
		const std::string Po =
			"# French texts for the test\n"
			"msgid \"\"\n"
			"msgstr \"\"\n"
			"\"Language: fr\\n\"\n"
			"\"Content-Type: text/plain; charset=UTF-8\\n\"\n"
			"\n"
			"# Translator note about this summary\n"
			"#: old_place.cpp:1\n"
			"#, fuzzy\n"
			"#| msgid \"Earlier summary\"\n"
			"msgctxt \"app.contacts,summary\"\n"
			"msgid \"Contact details\"\n"
			"msgstr \"Details du contact\"\n"
			"\n"
			"# Translator note on removed text\n"
			"#, fuzzy\n"
			"#| msgid \"Before\"\n"
			"msgctxt \"app.contacts,removed\"\n"
			"msgid \"Removed text\"\n"
			"msgstr \"Texte retire\"\n"
			"\n"
			"#~ #, fuzzy\n"
			"#~ msgid \"Ancient\"\n"
			"#~ msgstr \"Ancien\"\n";
		WriteTextFile(App / "i18n" / "fr.po", Po);
		const Core::FProgramResult First = RunStrata({"gather", Core::Utf8Of(App), Apps});
		CHECK_EQ(First.Code, 0);
		const std::string After = ReadTextFile(App / "i18n" / "fr.po");
		CHECK(Has(After, "# French texts for the test"));
		CHECK(Has(After, "Language: fr\\n"));
		CHECK(Has(After, "#: app.json"));
		CHECK(!Has(After, "#: old_place.cpp"));
		CHECK(Has(After, "msgstr \"Details du contact\""));
		const size_t Kept = After.find("msgctxt \"app.contacts,summary\"");
		CHECK(Kept != std::string::npos);
		if (Kept != std::string::npos)
		{
			const std::string Block = After.substr(After.rfind("\n\n", Kept), Kept - After.rfind("\n\n", Kept));
			CHECK(Has(Block, "# Translator note about this summary"));
			CHECK(Has(Block, "#, fuzzy"));
			CHECK(Has(Block, "#| msgid \"Earlier summary\""));
		}
		CHECK(!Has(After, "\nmsgctxt \"app.contacts,removed\""));
		CHECK(Has(After, "#~ # Translator note on removed text"));
		CHECK(Has(After, "#~ #, fuzzy"));
		CHECK(Has(After, "#~ #| msgid \"Before\""));
		CHECK(Has(After, "#~ msgctxt \"app.contacts,removed\""));
		CHECK(Has(After, "#~ msgstr \"Texte retire\""));
		CHECK(Has(After, "#~ #, fuzzy\n#~ msgid \"Ancient\""));
		CHECK(Has(After, "#~ msgstr \"Ancien\""));
		const Core::FProgramResult Second = RunStrata({"gather", Core::Utf8Of(App), Apps});
		CHECK_EQ(Second.Code, 0);
		CHECK_EQ(ReadTextFile(App / "i18n" / "fr.po"), After);
		std::filesystem::remove_all(App.parent_path());
	});
	Run("commands: a server is not started without a database, and says what is missing", []
	{
		for (const FStrings& Words : {FStrings{"serve", Apps}, FStrings{"serve", Apps, "--db", "memory"}})
		{
			const Core::FProgramResult Result = RunStrata(Words); // nothing in the environment names one: the tests have names of their own for it
			CHECK(Result.Code == 1 && Says(Result, "no PostgreSQL database is named"));
		}
		CHECK_EQ(RunStrata({"serve", Apps, "--in-memory"}).Code, 2);
	});
});
