// Notices to the operator (ir_notice.h): one row for each thing that happened, however often it happens until somebody
// has seen to it.
#include <base/models/ir_notice.h>

#include "basics/Text.h"

#include <algorithm>
#include <string>

namespace Strata::Base
{

	void NoteForOperator(const FEnv& Env, std::string_view Kind, std::string_view Key, std::string_view Text)
	{
		const size_t MostKey = 200, MostText = 2000; // a request's address or an error can be as long as it likes
		const std::string About(Core::CutAtLetter(Key, MostKey)), Said(Core::CutAtLetter(Text, MostText));
		const FEnv Root = Env.Sudo();
		const FRecordset Open = Search(Root["ir.notice"], FDomain{{"kind", ST_EQ, std::string(Kind)}, {"key", ST_EQ, About}, {"done", ST_EQ, false}}.Limit(1));
		if (!Open.IsEmpty())
		{
			Write(Open, Root.Vals({{"times", Open.Get("times").AsInt() + 1}, {"last_date", Now()}, {"name", Said}}));
			return;
		}
		const FRecordset Made = Create(Root["ir.notice"], Root.Vals({{"kind", std::string(Kind)}, {"key", About}, {"name", Said}}));
		Cast<FIrNotice>(Made).TellOperator();
	}

} // namespace Strata::Base
