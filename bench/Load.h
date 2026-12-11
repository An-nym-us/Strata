// What the benchmarks on PostgreSQL share: filling a model with rows.
#pragma once

#include <Strata/Host.h>
#include <Strata/Model.h>

#include <algorithm>
#include <cstdint>
#include <vector>

// Makes the records numbered From up to Rows, 10,000 to a call. Each call has an environment and a
// transaction of its own: an environment keeps what it has made until it goes away.
// ValuesOf(Chunk, Number) gives the values of record Number.
template <class F>
void LoadInChunks(const char* Model, int64_t From, int64_t Rows, F&& ValuesOf)
{
	for (int64_t Done = From; Done < Rows;)
	{
		const int64_t Count = std::min<int64_t>(10000, Rows - Done);
		auto ChunkHandle = Strata::Host::NewEnv();
		Strata::FEnv Chunk(ChunkHandle.get());
		std::vector<Strata::FVals> Many;
		Many.reserve(static_cast<size_t>(Count));
		for (int64_t Index = 0; Index < Count; ++Index)
		{
			Many.push_back(ValuesOf(Chunk, Done + Index));
		}
		Chunk[Model].CreateMany(Many);
		Chunk.Commit();
		Done += Count;
	}
}
