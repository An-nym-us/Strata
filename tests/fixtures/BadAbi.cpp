// Claims an interface version this host does not speak.
#include <Strata/Abi.h>
static int STRATA_CALL Define(const st_host_api*, st_appdef*)
{
	return 1;
}
extern "C" STRATA_EXPORT const st_app_info* STRATA_CALL strata_app_entry(void)
{
	static st_app_info Info{};
	Info.abi_version = 99;
	Info.struct_size = sizeof(st_app_info);
	Info.layout_hash = STRATA_LAYOUT_HASH;
	Info.name = "badabi";
	Info.version = "1.0";
	Info.depends = "";
	Info.summary = "";
	Info.define = &Define;
	return &Info;
}
