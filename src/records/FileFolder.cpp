// The file store in a folder of this computer, or one several servers share. Each database keeps its files in a folder of its
// own there, marked with what tells it apart from every other database, a copy of it too: a copy takes a folder of its own
// and only reads the one it came from (the owner, 2026-12-15).
#include "records/Files.h"
#include "Strata/BaseModels.h"
#include "Strata/Host.h"
#include "basics/Crypto.h"
#include "basics/OpenFile.h"
#include "basics/Secrets.h"
#include "basics/Text.h"
#include "records/Environment.h"

#include <cerrno>
#include <cstdio>
#include <filesystem>

#ifdef _WIN32
#	include <io.h>
#else
#	include <fcntl.h>
#	include <unistd.h>
#endif

namespace Strata::Core
{
	namespace FileSystem = std::filesystem;

	bool IsDatabaseId(std::string_view Id)
	{
		return Id.size() == 36 && Id.find_first_not_of("0123456789abcdef-") == std::string_view::npos;
	}

	namespace
	{

		// Everything written is on the disk itself, not on its way there.
		bool OnDisk(std::FILE* File)
		{
#ifdef _WIN32
			return std::fflush(File) == 0 && _commit(_fileno(File)) == 0; // untested: only a power cut shows what was not on the disk yet
#else
			return std::fflush(File) == 0 && fsync(fileno(File)) == 0;
#endif
		}

		// A file just made is in its folder on the disk itself too: on Linux the folder's entry is written apart from the file.
		bool NamedOnDisk([[maybe_unused]] const FileSystem::path& Folder)
		{
#ifdef _WIN32
			return true; // the file system writes a new name with the file
#else
			const int Opened = open(Folder.c_str(), O_RDONLY | O_DIRECTORY); // untested: Linux only
			const bool bDone = Opened >= 0 && fsync(Opened) == 0;            // untested: Linux only
			if (Opened >= 0)                                                 // untested: Linux only
			{
				close(Opened); // untested: Linux only
			}
			return bDone; // untested: Linux only
#endif
		}

		// Two letters of the key make a folder: no folder then holds millions of files.
		FileSystem::path Place(const FileSystem::path& Folder, const std::string& Key)
		{
			if (!IsFileKey(Key))
			{
				throw FError("not the key of a file");
			}
			return Folder / Key.substr(0, 2) / Key;
		}

		// review: keeping bytes safely on a disk (flushing, a full disk, a folder that several servers share)
		class FFolderStore : public IFileStore
		{
			FileSystem::path Root;                        // the folder as given: before folders per database, every file was here
			FileSystem::path Home;                        // this database's own folder in it; Root itself for a store of no database
			std::vector<FileSystem::path> EarlierFolders; // folders this database used before it was found to be a copy: read, never changed

			// Where the bytes of a key are: at home, where a file of the shared layout is moved first; else in a folder of before.
			FileSystem::path Found(const std::string& Key) const
			{
				FileSystem::path Path = Place(Home, Key);
				std::error_code Problem;
				if (Home == Root || FileSystem::exists(Path, Problem))
				{
					return Path;
				}
				FileSystem::path Shared = Place(Root, Key);
				if (FileSystem::exists(Shared, Problem))
				{
					FileSystem::create_directories(Path.parent_path(), Problem);
					FileSystem::rename(Shared, Path, Problem); // another server may have moved it already; one being read stays for now
					return FileSystem::exists(Path, Problem) ? Path : Shared;
				}
				for (const FileSystem::path& Folder : EarlierFolders)
				{
					if (FileSystem::exists(Place(Folder, Key), Problem))
					{
						return Place(Folder, Key);
					}
				}
				return Path;
			}

			// Where bytes are written: at home, where what is found elsewhere is brought first (a copy, from a folder of before).
			FileSystem::path ForWriting(const std::string& Key) const
			{
				const FileSystem::path Where = Found(Key);
				FileSystem::path Path = Place(Home, Key);
				std::error_code Problem;
				if (Where != Path) // untested: a file that was being added in pieces when its database was found to be a copy
				{
					FileSystem::create_directories(Path.parent_path(), Problem);                          // untested: as above
					FileSystem::copy_file(Where, Path, FileSystem::copy_options::skip_existing, Problem); // untested: as above
				}
				return Path;
			}

		public:
			FFolderStore(const std::string& Folder, const std::string& Own, const std::vector<std::string>& Earlier)
				: Root(PathFrom(Folder)), Home(Own.empty() ? Root : Root / Own)
			{
				std::error_code Problem;
				MakePrivateFolder(Root); // what the files hold is for the server alone (247)
				FileSystem::create_directories(Home, Problem);
				if (!FileSystem::is_directory(Home, Problem))
				{
					throw FError("the folder for files cannot be used: " + Folder);
				}
				for (const std::string& One : Earlier)
				{
					EarlierFolders.push_back(Root / One);
				}
			}
			void Put(const std::string& Key, uint64_t At, std::string_view Bytes) override
			{
				const FileSystem::path Path = ForWriting(Key);
				std::error_code Problem;
				FileSystem::create_directories(Path.parent_path(), Problem);
				errno = 0; // untested: what an earlier call left there would only be read after a full disk
				const bool bNew = !FileSystem::exists(Path, Problem);
				if (bNew && At > 0)
				{ // its first piece was written, and it has gone since: a new file would start with zeros
					throw FError("The file is not there any more. Add it again.");
				}
				FOpenFile File = OpenFile(Path, bNew ? "wb" : "r+b");
				if (File && GoTo(File.get(), At) && std::fwrite(Bytes.data(), 1, Bytes.size(), File.get()) == Bytes.size() && OnDisk(File.get()) && (!bNew || NamedOnDisk(Path.parent_path()))) // untested (without "OnDisk(File.get())"): as OnDisk
				{
					return;
				}
				if (errno == ENOSPC || FileSystem::space(Home, Problem).available < Bytes.size()) // untested: no test fills a disk
				{
					throw FStoreFull("There is no room left for files on the server. The file was not added."); // untested: as above
				}
				throw FError("Files cannot be kept right now. The file was not added.");
			}
			std::string Read(const std::string& Key, uint64_t At, size_t Most) const override
			{
				std::string Out(Most, '\0');
				const FOpenFile File = OpenFile(Found(Key), "rb");
				if (!File || !GoTo(File.get(), At))
				{
					throw FError("The file cannot be read right now.");
				}
				Out.resize(std::fread(Out.data(), 1, Most, File.get()));
				return Out;
			}
			// A folder of before is left as it is: the database it was found to be a copy of may still name the file.
			void Remove(const std::string& Key) override
			{
				FileSystem::remove(Place(Home, Key)); // throws when it is there and cannot go
				FileSystem::remove(Place(Root, Key));
			}
			void TakeHome(const std::string& Key) override
			{
				(void)Found(Key);
			}
			std::vector<std::string> KeysWritten(FTime After, FTime Before, size_t Most) const override;
		};

		// Files of this database's own folder last written in that time. The shared folder of before is never gone through:
		// what is there may be another database's.
		std::vector<std::string> FFolderStore::KeysWritten(FTime After, FTime Before, size_t Most) const
		{
			std::vector<std::string> Out;
			std::error_code Problem;
			if (Home == Root)
			{
				return Out;
			}
			for (FileSystem::recursive_directory_iterator One(Home, FileSystem::directory_options::skip_permission_denied, Problem), End; One != End && Out.size() < Most; One.increment(Problem))
			{
				const std::string Name = One->path().filename().string();
				if (!One->is_regular_file(Problem) || !IsFileKey(Name))
				{
					continue;
				}
				const FTime Written = std::chrono::time_point_cast<FTime::duration>(std::chrono::clock_cast<std::chrono::system_clock>(One->last_write_time(Problem)));
				if (Written >= After && Written < Before)
				{
					Out.push_back(Name);
				}
			}
			return Out;
		}

		std::string NewDatabaseId()
		{
			const std::string Hex = Crypto::Hex(Crypto::RandomBytes(16));
			return Hex.substr(0, 8) + "-" + Hex.substr(8, 4) + "-" + Hex.substr(12, 4) + "-" + Hex.substr(16, 4) + "-" + Hex.substr(20);
		}

		// The folder is this database's: marked with `Mark` now, or by it before. False: another database marked it.
		bool MarkFolder(const FileSystem::path& Home, const std::string& Mark)
		{
			std::error_code Problem;
			FileSystem::create_directories(Home, Problem);
			const FileSystem::path Path = Home / "database";
			if (FOpenFile Made = OpenFile(Path, "wbx"))
			{ // the first: nobody else can have made it in between
				if (std::fwrite(Mark.data(), 1, Mark.size(), Made.get()) != Mark.size() || !OnDisk(Made.get()) || !NamedOnDisk(Home))
				{
					throw FError("the folder for files cannot be marked: " + Home.string()); // untested: a full disk
				}
				return true;
			}
			const FOpenFile Kept = OpenFile(Path, "rb");
			std::string Said(Mark.size() + 1, '\0');
			Said.resize(Kept ? std::fread(Said.data(), 1, Said.size(), Kept.get()) : 0);
			return Said == Mark;
		}

		std::vector<std::string> EarlierIds(const std::string& Text)
		{
			std::vector<std::string> Out;
			for (const std::string& One : Split(Text, ','))
			{
				if (IsDatabaseId(One))
				{
					Out.emplace_back(One);
				}
			}
			return Out;
		}

	} // namespace

	bool IsFileKey(std::string_view Key)
	{
		return Key.size() == 64 && Key.find_first_not_of("0123456789abcdef") == std::string_view::npos;
	}

	std::shared_ptr<IFileStore> OpenFolderStore(const std::string& Folder, const std::string& Own, const std::vector<std::string>& Before)
	{
		return std::make_shared<FFolderStore>(Folder, Own, Before);
	}

	namespace
	{
		// The id of the database is there: made the first time. Of two servers that make it at once, one gives way and reads it.
		void MakeDatabaseId()
		{
			for (int Try = 1;; ++Try)
			{
				try
				{
					const Host::FEnvPtr Handle = Host::NewEnv();
					Strata::FEnv System{Handle.get()};
					FIrConfigParameter Parameters = Cast<FIrConfigParameter>(System.Sudo()["ir.config_parameter"]);
					if (!IsDatabaseId(Parameters.GetParam("database.uuid", "")))
					{
						Parameters.SetParam("database.uuid", NewDatabaseId());
					}
					System.Commit();
					return;
				}
				catch (const std::exception&)
				{
					if (Try == 2) // untested: two servers of one database started at the same moment
					{
						throw; // untested: as above
					}
				}
			}
		}
	} // namespace

	// Files put into a bucket are only there: a server started without it, or with another, would find none of them and say
	// of each that it cannot be read.
	static void RememberPlace(FIrConfigParameter& Parameters, const IFileStore& Store)
	{
		const std::string Kept = Parameters.GetParam("database.files_place", "yes"), Now = Store.PlaceName();
		if (Kept != "yes" && Kept != Now)
		{
			throw FError("the files of this database are in the " + Kept + ": the s3_ settings have to name it");
		}
		Parameters.SetParam("database.files_place", Now);
	}

	std::shared_ptr<IFileStore> OpenDatabaseFiles(const std::string& Folder)
	{
		const FileSystem::path Root = PathFrom(Folder);
		return OpenMarkedFiles([&](const std::string& Own, const std::string& Mark)
		{ return MarkFolder(Root / Own, Mark); },
		                       [&](const std::string& Own, const std::vector<std::string>& Before)
		{ return OpenFolderStore(Folder, Own, Before); });
	}

	std::shared_ptr<IFileStore> OpenMarkedFiles(const std::function<bool(const std::string&, const std::string&)>& Mark,
	                                            const std::function<std::shared_ptr<IFileStore>(const std::string&, const std::vector<std::string>&)>& Open)
	{
		MakeDatabaseId();
		const Host::FEnvPtr Handle = Host::NewEnv();
		Strata::FEnv System{Handle.get()};
		FEnv* const Env = Owner(System.Raw());
		FIrConfigParameter Parameters = Cast<FIrConfigParameter>(System.Sudo()["ir.config_parameter"]);
		const FRecordset Held = Base::Search(Parameters, FDomain{{"key", ST_EQ, "database.uuid"}}.Limit(1));
		Env->Store().LockRow(ClassOf(Held)->Table, Held.Id()); // access: the system's own setting; the servers of a copy take one id together
		Env->Forget();                                         // what is read from here on is as the one before left it
		std::string Own = Parameters.GetParam("database.uuid", "");
		std::string Earlier = Parameters.GetParam("database.files_before", "");
		if (!Mark(Own, Env->Store().Fingerprint()))
		{ // a copy of the database whose folder it is, or that one of this: from now on apart
			Earlier += (Earlier.empty() ? "" : ",") + Own;
			Own = NewDatabaseId();
			Parameters.SetParam("database.uuid", Own);
			Parameters.SetParam("database.files_before", Earlier);
			if (!Mark(Own, Env->Store().Fingerprint())) // untested (never so): a new id is never taken
			{
				throw FError("the place for files cannot be marked: " + Own); // untested: a new id is never taken
			}
		}
		const std::shared_ptr<IFileStore> Store = Open(Own, EarlierIds(Earlier));
		RememberPlace(Parameters, *Store);
		System.Commit();
		return Store;
	}

} // namespace Strata::Core
