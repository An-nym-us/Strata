// Fuzz target: a value as PostgreSQL answers it, in text or in binary form, of each type of column Strata reads back
// (ValueAt, PostgresValues.cpp; 314). The answer is made here, no server is asked: whatever bytes it holds, a value
// comes out or the reading is refused, and nothing is read beyond them.

#include "Fuzz.h"

#include "storage/PostgresValues.h"

#include <iterator>

STRATA_FUZZ_TARGET(DatabaseAnswers)
{
	using namespace Strata::Core;
	if (Input.empty())
	{
		return;
	}
	const uint8_t Choice = static_cast<uint8_t>(Input[0]);
	const std::string Bytes(Input.substr(1));
	PGresAttDesc Column{};
	Column.name = const_cast<char*>("value");
	Column.typid = ReadTypes[(Choice >> 1) % std::size(ReadTypes)];
	Column.format = Choice & 1; // 1: binary
	Column.typlen = -1;
	Column.atttypmod = -1;
	const FQueryResult Answer(PQmakeEmptyPGresult(nullptr, PGRES_TUPLES_OK));
	if (!Answer || !PQsetResultAttrs(Answer.get(), 1, &Column) || !PQsetvalue(Answer.get(), 0, 0, const_cast<char*>(Bytes.data()), static_cast<int>(Bytes.size())))
	{
		Strata::Fuzz::Found("libpq could not make an answer");
	}
	try
	{
		(void)ValueAt(Answer.get(), 0, 0);
	}
	catch (const Strata::FError&)
	{ // refused: a value Strata never writes
	}
}
