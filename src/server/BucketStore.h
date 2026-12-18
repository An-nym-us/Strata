// The file store in a bucket of an object store (Amazon S3, or another that speaks as it does), for several servers
// that share no folder.
#pragma once

#include "records/Files.h"
#include "server/BucketRequest.h"

#include <memory>
#include <string>
#include <vector>

namespace Strata::Server
{

	// Files under the name `Own` in the bucket, reading also what is under the names `Before` and what is still in `Folder`,
	// where the files were until a bucket was chosen (or none): those are brought over one by one (TakeHome).
	std::shared_ptr<Core::IFileStore> OpenBucketStore(const std::shared_ptr<const FBucket>& Bucket, const std::string& Own, const std::vector<std::string>& Before, const std::shared_ptr<Core::IFileStore>& Folder);
	// The store of the database the host serves, under a name of its own in the bucket, as OpenDatabaseFiles does in a
	// folder. `Folder`: where its files were kept before, or empty.
	std::shared_ptr<Core::IFileStore> OpenDatabaseBucket(const FBucketPlace& Place, const std::string& Folder);

} // namespace Strata::Server
