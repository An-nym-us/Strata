// Fuzz target: dates and times written as text (FDateValue::Parse, FDatetimeValue::Parse).
// What is taken must be written back the way Odoo writes it and read again as the same moment.
#include "Fuzz.h"

using namespace Strata;

STRATA_FUZZ_TARGET(Dates)
{
	FDateValue Day, DayAgain;
	if (FDateValue::Parse(Input, Day))
	{
		Fuzz::Expect(FDateValue::Parse(Day.ToString(), DayAgain) && DayAgain == Day, "a date does not read back as itself");
	}
	FDatetimeValue Moment, MomentAgain;
	if (FDatetimeValue::Parse(Input, Moment))
	{
		Fuzz::Expect(FDatetimeValue::Parse(Moment.ToString(), MomentAgain) && MomentAgain == Moment, "a date and time does not read back as itself");
	}
}
