// Claims an interface version this host does not speak: a newer one (99), or with
// FIXTURE_ABI set by the build, an older one, as a library built before the host was.
#include <Strata/Abi.h>
#ifndef FIXTURE_ABI
#	define FIXTURE_ABI 99
#	define FIXTURE_NAME "badabi"
#endif
static int STRATA_CALL Define(const st_host_api*, st_appdef*)
{
	return 1;
}
extern "C" STRATA_EXPORT const st_app_info* STRATA_CALL strata_app_entry(void);
extern "C" STRATA_EXPORT const st_app_info* STRATA_CALL strata_app_entry(void)
{
	static st_app_info Info{};
	Info.abi_version = FIXTURE_ABI;
	Info.struct_size = sizeof(st_app_info);
	Info.layout_hash = STRATA_LAYOUT_HASH;
	Info.name = FIXTURE_NAME;
	Info.version = "1.0";
	Info.depends = "";
	Info.summary = "";
	Info.define = &Define;
	return &Info;
}
