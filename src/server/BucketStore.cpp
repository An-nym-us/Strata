// The file store in a bucket (BucketStore.h). What is put into a bucket cannot be added to, and files arrive in pieces: each
// piece is an object of its own, "<database>/<key>/<where it begins>". A piece sent again replaces itself, and any server
// can take the next one, as none of them remembers anything about the file.
#include "server/BucketStore.h"
#include "basics/Text.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>

namespace Strata::Server
{

	namespace
	{

		constexpr int OffsetDigits = 12; // as many for each, so that the list of a file's pieces is in their order

		// What the names of all pieces of a file begin with. Only ever made of a key: with an empty one, or a path, it would be
		// the beginning of other files' names as well.
		std::string NameOfFile(const std::string& Own, const std::string& Key)
		{
			if (!Core::IsFileKey(Key))
			{
				throw FError("not the key of a file");
			}
			return Own + "/" + Key + "/";
		}

		std::string PieceName(const std::string& Own, const std::string& Key, uint64_t At)
		{
			return NameOfFile(Own, Key) + std::format("{:0{}}", At, OffsetDigits);
		}

		// The key and the place of a piece from the name of its object; none for what is no piece (the mark of a database).
		std::optional<std::pair<std::string, uint64_t>> PieceOf(const std::string& Name)
		{
			const std::vector<std::string> Parts = Core::Split(Name, '/');
			if (Parts.size() != 3 || !Core::IsFileKey(Parts[1]))
			{
				return std::nullopt;
			}
			const std::optional<int64_t> At = Core::WholeNumber(Parts[2]);
			return At && *At >= 0 ? std::optional(std::pair(Parts[1], static_cast<uint64_t>(*At))) : std::nullopt;
		}

		// review: keeping bytes safely in an object store: pieces, two servers at once, a file half brought over from a folder
		class FBucketStore : public Core::IFileStore
		{
			std::shared_ptr<const FBucket> Bucket;
			std::string Home;                         // the name this database's files are under
			std::vector<std::string> EarlierNames;    // names it used before it was found to be a copy: read, never changed
			std::shared_ptr<Core::IFileStore> Folder; // where its files were before there was a bucket

			// Goes through all objects whose names begin so, until `Look` has seen enough (false).
			void Each(const std::string& Beginning, const std::function<bool(const FBucketObject&)>& Look) const
			{
				std::string More;
				do
				{
					const FBucketList List = Bucket->List(Beginning, More);
					if (!std::ranges::all_of(List.Objects, Look))
					{
						return;
					}
					More = List.More;
				} while (!More.empty());
			}

			// Whether the beginning of a file is under a name: it is the first written, and the last brought over.
			bool HasBeginning(const std::string& Own, const std::string& Key) const
			{
				FBucketRequest Request;
				Request.Method = "HEAD";
				Request.Object = PieceName(Own, Key, 0);
				const int Status = Bucket->Ask(Request).Status;
				if (Status != 200 && Status != 404)
				{
					throw FError("Files cannot be reached right now.");
				}
				return Status == 200;
			}

			// Up to `Most` bytes of one piece from a place in the file on; none when there is no such piece or it ends before.
			std::optional<std::string> ReadPiece(const std::string& Own, const std::string& Key, uint64_t Piece, uint64_t At, size_t Most) const
			{
				FBucketRequest Request;
				Request.Object = PieceName(Own, Key, Piece);
				Request.Headers["range"] = std::format("bytes={}-{}", At - Piece, At - Piece + Most - 1);
				FBucketAnswer Answer = Bucket->Ask(Request);
				if (Answer.Status == 404 || Answer.Status == 416)
				{
					return std::nullopt;
				}
				if (Answer.Status != 206)
				{
					throw FError("The file cannot be read right now.");
				}
				return std::move(Answer.Body);
			}

			// The first bytes of a read. Pieces are as long as the web client sends them, as a rule; where they are not, the
			// list of them says which one holds the place. `bThere`: there is something of the file under this name.
			std::optional<std::string> ReadFirst(const std::string& Own, const std::string& Key, uint64_t At, size_t Most, bool& bThere) const
			{
				if (std::optional<std::string> Out = ReadPiece(Own, Key, At - At % Core::FilePieceBytes, At, Most))
				{
					return Out;
				}
				uint64_t Holding = 0;
				Each(NameOfFile(Own, Key), [&](const FBucketObject& One)
				{
					const auto Piece = PieceOf(One.Name);
					if (Piece && Piece->second <= At)
					{
						bThere = true;
						Holding = Piece->second;
					}
					return true;
				});
				return bThere ? ReadPiece(Own, Key, Holding, At, Most) : std::nullopt;
			}

			// The file from a place on, piece after piece; none when nothing of it is under this name.
			std::optional<std::string> ReadUnder(const std::string& Own, const std::string& Key, uint64_t At, size_t Most) const
			{
				bool bThere = false;
				std::optional<std::string> Out = ReadFirst(Own, Key, At, Most, bThere);
				if (!Out)
				{
					return bThere ? std::optional<std::string>("") : std::nullopt;
				}
				while (Out->size() < Most)
				{
					const uint64_t Next = At + Out->size();
					const std::optional<std::string> Piece = ReadPiece(Own, Key, Next, Next, Most - Out->size());
					if (!Piece)
					{
						break;
					}
					*Out += *Piece;
				}
				return Out;
			}

			// The file as it was kept before it came here.
			std::string ReadEarlier(const std::string& Key, uint64_t At, size_t Most) const
			{
				for (const std::string& Name : EarlierNames)
				{
					if (std::optional<std::string> Out = ReadUnder(Name, Key, At, Most))
					{
						return std::move(*Out);
					}
				}
				if (Folder)
				{
					return Folder->Read(Key, At, Most);
				}
				throw FError("The file cannot be read right now.");
			}

			void PutPiece(const std::string& Key, uint64_t At, std::string_view Bytes) const
			{
				FBucketRequest Request;
				Request.Method = "PUT";
				Request.Object = PieceName(Home, Key, At);
				Request.Body = Bytes;
				const FBucketAnswer Answer = Bucket->Ask(Request);
				if (Answer.Status == 507)
				{
					throw Core::FStoreFull("There is no room left for files on the server. The file was not added.");
				}
				if (Answer.Status != 200)
				{
					throw FError("Files cannot be kept right now. The file was not added.");
				}
			}

		public:
			FBucketStore(std::shared_ptr<const FBucket> InBucket, std::string Own, std::vector<std::string> Before, std::shared_ptr<Core::IFileStore> InFolder)
				: Bucket(std::move(InBucket)), Home(std::move(Own)), EarlierNames(std::move(Before)), Folder(std::move(InFolder))
			{
			}
			void Put(const std::string& Key, uint64_t At, std::string_view Bytes) override
			{
				if (At > 0 && !HasBeginning(Home, Key))
				{ // its first piece was written, and it has gone since
					throw FError("The file is not there any more. Add it again.");
				}
				PutPiece(Key, At, Bytes);
			}
			std::string Read(const std::string& Key, uint64_t At, size_t Most) const override
			{
				std::optional<std::string> Out = ReadUnder(Home, Key, At, Most);
				// untested (without "Out->size() == Most"; without "!Folder"): the store is asked once more than it has to be
				const bool bWhole = Out && (Out->size() == Most || !Folder || HasBeginning(Home, Key)); // else half of it was brought over
				return bWhole ? std::move(*Out) : ReadEarlier(Key, At, Most);
			}
			// What is under a name of before is left as it is: the database it was found to be a copy of may still name it.
			void Remove(const std::string& Key) override
			{
				std::vector<std::string> Names;
				Each(NameOfFile(Home, Key), [&](const FBucketObject& One)
				{ return Names.push_back(One.Name), true; });
				for (const std::string& Name : Names)
				{
					FBucketRequest Request;
					Request.Method = "DELETE";
					Request.Object = Name;
					if (const int Status = Bucket->Ask(Request).Status; Status != 204)
					{
						throw FError("the file store refuses to delete a file: it answered " + std::to_string(Status));
					}
				}
				if (Folder)
				{
					Folder->Remove(Key);
				}
			}
			// Brings a file over from the folder: its first piece last, so that one half brought over is still read there.
			void TakeHome(const std::string& Key) override
			{
				if (!Folder || HasBeginning(Home, Key))
				{
					return;
				}
				std::string First;
				try
				{
					First = Folder->Read(Key, 0, Core::FilePieceBytes);
				}
				catch (const FError&)
				{
					return; // it is not there either: nothing to bring
				}
				uint64_t At = First.size();
				for (std::string Piece = First; Piece.size() == Core::FilePieceBytes; At += Piece.size())
				{
					Piece = Folder->Read(Key, At, Core::FilePieceBytes);
					if (!Piece.empty())
					{
						PutPiece(Key, At, Piece);
					}
				}
				PutPiece(Key, 0, First);
				Folder->Remove(Key);
			}
			std::string PlaceName() const override
			{
				return "bucket " + Bucket->Name();
			}
			std::vector<std::string> KeysWritten(FTime After, FTime Before, size_t Most) const override
			{
				std::map<std::string, int64_t> Last; // when the newest piece of each file was written
				Each(Home + "/", [&](const FBucketObject& One)
				{
					if (const auto Piece = PieceOf(One.Name))
					{
						int64_t& Newest = Last[Piece->first];
						Newest = std::max(Newest, One.Written);
					}
					return true;
				});
				std::vector<std::string> Out;
				for (const auto& [Key, Written] : Last)
				{
					const FTime Moment{std::chrono::seconds(Written)};
					if (Moment >= After && Moment < Before && Out.size() < Most)
					{
						Out.push_back(Key);
					}
				}
				return Out;
			}
		};

		// The name is this database's: marked with `Mark` now, or by it before. False: another database marked it.
		bool MarkName(const FBucket& Bucket, const std::string& Own, const std::string& Mark)
		{
			FBucketRequest Request;
			Request.Method = "PUT";
			Request.Object = Own + "/database";
			Request.Headers["if-none-match"] = "*"; // only the first writes it, whoever else tries at the same moment
			Request.Body = Mark;
			const int Status = Bucket.Ask(Request).Status;
			if (Status == 200)
			{
				return true;
			}
			if (Status != 412 && Status != 409) // untested (without "Status != 409"): two servers that write it at the same moment
			{
				throw FError("the bucket cannot be written to: the store answered " + std::to_string(Status));
			}
			FBucketRequest Again;
			Again.Object = Request.Object;
			return Bucket.Ask(Again).Body == Mark;
		}

	} // namespace

	std::shared_ptr<Core::IFileStore> OpenBucketStore(const std::shared_ptr<const FBucket>& Bucket, const std::string& Own, const std::vector<std::string>& Before, const std::shared_ptr<Core::IFileStore>& Folder)
	{
		return std::make_shared<FBucketStore>(Bucket, Own, Before, Folder);
	}

	std::shared_ptr<Core::IFileStore> OpenDatabaseBucket(const FBucketPlace& Place, const std::string& Folder)
	{
		const auto Bucket = std::make_shared<const FBucket>(Place);
		std::error_code Problem;
		const bool bFolder = std::filesystem::is_directory(Core::PathFrom(Folder), Problem);
		return Core::OpenMarkedFiles([&](const std::string& Own, const std::string& Mark)
		{ return MarkName(*Bucket, Own, Mark); },
		                             [&](const std::string& Own, const std::vector<std::string>& Before)
		{ return OpenBucketStore(Bucket, Own, Before, bFolder ? Core::OpenFolderStore(Folder, Own, Before) : nullptr); });
	}

} // namespace Strata::Server
