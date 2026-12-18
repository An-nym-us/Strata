// The file store and the life of a file: added by somebody, taken by the record whose field names it,
// deleted with that record or when the field names another.
#include "records/Files.h"
#include "basics/Text.h"
#include "records/Database.h"
#include "records/Environment.h"

#include "basics/Crypto.h"
#include "records/EnvParts.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <mutex>
#include <chrono>
#include <set>

#ifdef _WIN32
#	include <io.h>
#else
#	include <fcntl.h>
#	include <unistd.h>
#endif

namespace Strata::Core
{
	namespace FileSystem = std::filesystem;

	namespace
	{

		std::mutex GStoreMutex;
		std::shared_ptr<IFileStore> GStore;

		bool StartsWith(std::string_view Text, std::string_view Begin, size_t At = 0)
		{
			return Text.size() >= At + Begin.size() && Text.substr(At, Begin.size()) == Begin;
		}

		// Whether a person could read the bytes: UTF-8 (a character cut off at the end does not count) without control characters.
		bool IsReadable(std::string_view Start)
		{
			const bool bControl = std::any_of(Start.begin(), Start.end(), [](char One)
			{ return static_cast<unsigned char>(One) < 32 && One != '\n' && One != '\r' && One != '\t'; });
			size_t End = Start.size();
			while (End > 0 && Start.size() - End < 3 && (static_cast<unsigned char>(Start[End - 1]) & 0xC0) == 0x80)
			{
				--End;
			}
			if (End > 0 && (static_cast<unsigned char>(Start[End - 1]) & 0xC0) == 0xC0) // the first byte of a character
			{
				--End;
			}
			return !bControl && IsUtf8(Start.substr(0, End));
		}

		// The files that belong to records through one field, and those the records name in it now.
		class FSettling
		{
			FEnv* Env;
			FModelClass* Model;
			const FField& Field;
			const std::vector<st_id>& Ids;
			FRecordset Files;
			std::map<st_id, st_id> Named; // file -> the record that names it

		public:
			FSettling(FEnv* InEnv, FModelClass* InModel, const FField& InField, const std::vector<st_id>& InIds)
				: Env(InEnv), Model(InModel), Field(InField), Ids(InIds), Files(ModelOf(InEnv, InField.LinkedModel->Name).Sudo())
			{
			}
			void Run()
			{
				ReadNamed();
				std::vector<st_id> Gone;
				const FRecordset Owned = Base::Search(Files, FDomain{{"res_model", ST_EQ, Model->NameText}, {"res_field", ST_EQ, NameToText(Field.Name)}, {"res_id", ST_IN, FValue::Ids(Ids)}});
				for (const FRecordset One : Owned)
				{
					if (Named.erase(One.Id()) == 0) // a write names the same files for all its records: one named still is its own record's
					{
						Gone.push_back(One.Id());
					}
				}
				for (const auto& [File, Record] : Named)
				{
					Take(File, Record);
				}
				Base::Unlink(Files.Browse(Gone.data(), static_cast<uint32_t>(Gone.size())));
			}

		private:
			void ReadNamed()
			{
				const std::string Name = NameToText(Field.Name);
				for (const FRecordset Record : ModelOf(Env, Model->Name).Sudo().Browse(Ids.data(), static_cast<uint32_t>(Ids.size())))
				{
					for (const st_id File : Record.Related(Name).Ids())
					{
						if (!Named.emplace(File, Record.Id()).second)
						{
							Refuse();
						}
					}
				}
			}
			[[noreturn]] static void Refuse()
			{
				throw FError("The file is not there any more, or it belongs to another record. Add it again.");
			}
			// The file is the record's from now on: only one that is whole, nobody's yet, and added by the same person, not by
			// an AI agent of theirs (the owner, 2026-12-15). Held first, so that of two saves at once one takes it.
			void Take(st_id File, st_id Record) const
			{
				if (Env->Who.Agent)
				{
					throw FError("An AI agent does not hand on files: the person adds them to the record themselves.");
				}
				Env->Store().LockRow(Field.LinkedModel->Table, File); // access: the row of a file the request names, read just below
				const FRecordset One = Files.Browse({File});
				const bool bFree = One.Get("res_model").IsNull() && One.Get("ready").AsBool();
				if (!bFree || One.Related("create_uid").Id() != Env->Who.Uid)
				{
					Refuse();
				}
				Base::Write(One, Files.Env().Vals({{"res_model", Model->NameText}, {"res_field", NameToText(Field.Name)}, {"res_id", Record}}));
			}
		};

	} // namespace

	void SetFileStore(std::shared_ptr<IFileStore> Store)
	{
		const std::lock_guard Lock(GStoreMutex);
		GStore = std::move(Store);
	}

	std::shared_ptr<IFileStore> FileStore()
	{
		const std::lock_guard Lock(GStoreMutex);
		return GStore;
	}

	void NoteBytesStored(FEnv* Env, const std::string& Key)
	{
		Env->AfterCommit.NoteBytesStored(Key, Env->Transaction.LatestSavepoint());
	}

	bool AddSmallCopy(const FRecordset& File, std::string_view Bytes)
	{
		FEnv* const Env = Owner(File.Env().Raw());
		Env->Store().LockRow(ClassOf(File)->Table, File.Id()); // access: the row of a file its caller may change
		const FRecordset Unsaid = Base::Search(File.Sudo(), FDomain{{"id", ST_EQ, FValue(File.Id())}, {"small_key", ST_EQ, FValue()}});
		if (Unsaid.Ids().empty())
		{ // another one was kept meanwhile: asked of the database, as what this one read before may be older
			return false;
		}
		const std::shared_ptr<IFileStore> Store = FileStore();
		const std::string Key = Crypto::Hex(Crypto::RandomBytes(32));
		Store->Put(Key, 0, Bytes);
		NoteBytesStored(Env, Key);
		Base::Write(File, File.Env().Vals({{"small_key", Key}}));
		return true;
	}

	FFileKind KindOfBytes(std::string_view Start)
	{
		struct FMark
		{
			std::string_view Begin;
			const char* Mime;
			bool bPicture;
		};
		using namespace std::string_view_literals;
		static constexpr FMark Marks[] = {{"\x89PNG\r\n\x1a\n"sv, "image/png", true}, {"\xff\xd8\xff"sv, "image/jpeg", true}, {"GIF87a"sv, "image/gif", true}, {"GIF89a"sv, "image/gif", true}, {"%PDF-"sv, "application/pdf", false}};
		for (const FMark& Mark : Marks)
		{
			if (StartsWith(Start, Mark.Begin))
			{
				return {Mark.Mime, true, Mark.bPicture};
			}
		}
		if (StartsWith(Start, "RIFF") && StartsWith(Start, "WEBP", 8))
		{
			return {"image/webp", true, true};
		}
		if (StartsWith(Start, "ftyp", 4) && (StartsWith(Start, "isom", 8) || StartsWith(Start, "mp4", 8) || StartsWith(Start, "avc1", 8)))
		{
			return {"video/mp4", true, false};
		}
		if (IsReadable(Start))
		{ // a web page or a program is text too: it is shown as the text it is, and never run
			return {"text/plain; charset=utf-8", true, false};
		}
		return {"application/octet-stream", false, false};
	}

	// review: whose a file is: who may hand one to a record, and what happens to the one before
	void SettleFiles(FEnv* Env, FModelClass* Model, const std::vector<uint32_t>* Slots, const std::vector<st_id>& Ids)
	{
		if (Env->bDraft)
		{
			return; // a form being filled in owns nothing yet
		}
		for (const uint32_t Slot : Model->FileSlots)
		{
			if (!Slots || std::find(Slots->begin(), Slots->end(), Slot) != Slots->end()) // untested (always so): a field that was not written names the files it named before
			{
				FSettling(Env, Model, Model->Fields[Slot], Ids).Run();
			}
		}
	}

	void DeleteFilesOf(FEnv* Env, const FModelClass* Model, const std::vector<st_id>& Ids)
	{
		static const st_name FilesName = MakePermanentName("ir.attachment");
		const FRecordset Files = ModelOf(Env, FilesName).Sudo();
		Base::Unlink(Base::Search(Files, FDomain{{"res_model", ST_EQ, Model->NameText}, {"res_id", ST_IN, FValue::Ids(Ids)}}));
	}

	void NoteFilesGoing(FEnv* Env, const std::vector<st_id>& Ids)
	{
		static const st_name FilesName = MakePermanentName("ir.attachment"), GoingName = MakePermanentName("ir.attachment.going");
		const FRecordset Going = ModelOf(Env, GoingName).Sudo(), Files = ModelOf(Env, FilesName).Sudo();
		for (const FRecordset File : Files.Browse(Ids.data(), static_cast<uint32_t>(Ids.size())))
		{
			for (const char* Key : {"store_key", "small_key"})
			{
				const FValue Held = File.Get(Key);
				// A copy of a file holds the same bytes: they go with the last that holds them (F10).
				// review: a copy made in a transaction that began before this one ends may still name bytes this one removes
				// speed: a count for each key of each file that goes
				FDomain Others;
				Others.Operator(ST_OR).Where("store_key", ST_EQ, Held).Where("small_key", ST_EQ, Held).Where("id", ST_NOT_IN, FValue::Ids(Ids));
				if (!Held.IsNull() && Base::SearchCount(Files, Others.WithArchived()) == 0)
				{
					Base::Create(Going, Going.Env().Vals({{"store_key", Held}}));
				}
			}
		}
		Env->AfterCommit.NoteFilesGoing();
	}

	void RemoveNotedFiles(FDatabase* Database) noexcept
	{
		try
		{
			const std::shared_ptr<IFileStore> Store = FileStore();
			if (!Store)
			{
				return;
			}
			FEnv System(Database);
			const Strata::FEnv AppEnv(System.Raw());
			std::vector<st_id> Done;
			for (const FRecordset One : Base::Search(AppEnv["ir.attachment.going"], FDomain().Limit(10000)))
			{
				try
				{
					Store->Remove(std::string(One.Get("store_key").AsStr()));
					Done.push_back(One.Id());
				}
				catch (const std::exception& Problem)
				{ // somebody is reading it, or the store is away: the next time
					std::cerr << "strata: a deleted file is still on the disk: " << Problem.what() << "\n";
				}
			}
			Base::Unlink(AppEnv["ir.attachment.going"].Browse(Done.data(), static_cast<uint32_t>(Done.size())));
			System.Commit();
		}
		catch (const std::exception& Problem)
		{                                                                                               // untested: another server was just as quick; what is written down is looked at again
			std::cerr << "strata: deleted files could not be cleared away: " << Problem.what() << "\n"; // untested: as above
		}
	}

} // namespace Strata::Core
