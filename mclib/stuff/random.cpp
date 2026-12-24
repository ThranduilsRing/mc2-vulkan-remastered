//===========================================================================//
// File:	random.cc                                                        //
// Contents: Implementation details for the random number generator          //
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include"stuffheaders.hpp"
#include "../sim_overlap.h"

namespace
{
	// A draw is 0 to 32767 on every platform, like the numbers of gos_rand that fill the table. The limit of the C library's
	// own rand() is no help here: it is far higher on Linux and macOS.
	constexpr int DRAW_RANGE = 32768;
}

std::uint64_t Random::GetDrawCount()
{
	return Instance ? Instance->m_drawCount : 0;
}

Random::State Random::GetState()
{
	State state{{}, Index, GetDrawCount()};
	for (std::size_t i = 0; i < state.numbers.size(); ++i)
		state.numbers[i] = Numbers[i];
	return state;
}

int
	Random::Numbers[250];
int
	Random::Index = -1;

std::unique_ptr<Random>
	Random::Instance;

//~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
//
void
	Random::InitializeClass()
{
	Verify(!Random::Instance);
	Verify(Index == -1);
	Random::Instance.reset(new Random);	// private constructor: make_unique cannot reach it
	Register_Pointer(Random::Instance.get());
}

//~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
//
void
	Random::TerminateClass()
{
	Unregister_Pointer(Random::Instance.get());
	Random::Instance.reset();
	Index = -1;
}

//
//###########################################################################
//###########################################################################
//
// Refills the table from a private gos_rand stream seeded from `seed`. The caller (Mission::init) re-seeds the simulation
// stream straight afterwards, so this does not shift the sim draw sequence.
void Random::Reseed(unsigned int seed)
{
	if (Instance == nullptr)
		return;
	gos_srand(seed ^ 0x5F0C3A11u);
	Init();
}

//
//###########################################################################
//###########################################################################
//
void Random::Init()
{
	Index = 0;
	for (int& number : Numbers)
		number = gos_rand();

	//
	//----------------------------------------------------------------------
	// XOR never sets a bit that is clear in both of its numbers. Fourteen
	// entries spread over the table therefore get a highest bit of their
	// own, whatever the fill gave them: 1xx..., 01x..., 001..., and so on
	//----------------------------------------------------------------------
	//
	int entry = 14;
	for (int top_bit = DRAW_RANGE / 2; top_bit > 1; top_bit /= 2)
	{
		Numbers[entry] = (Numbers[entry] & (top_bit - 1)) | top_bit;
		entry += 11;
	}
}

//
//###########################################################################
//###########################################################################
//
int
	Random::GetRandomInt()
{
    mc2::overlap::assertMainThread("rng::gosFX");
	++Instance->m_drawCount;
	int
		indent,
		result;

	//
	//------------------------------------------------------------------
	// The random number generated will be the result of an XOR with the
	// element 103 positions further (wrapping around) in the table
	//------------------------------------------------------------------
	//
	indent = (Index>=147)?Index-147:Index+103;
	result = Numbers[Index]^Numbers[indent];

	//
	//------------------------------------------------------------------------
	// Replace the current random number with the new one generated, increment
	// the buffer index pointer, and return the number
	//------------------------------------------------------------------------
	//
	Numbers[Index] = result;
	if (++Index == ELEMENTS(Numbers))
		Index=0;
	return result;
}

//
//###########################################################################
//###########################################################################
//
Scalar
	Random::GetFraction()
{
	return static_cast<Scalar>(GetRandomInt()) / static_cast<Scalar>(DRAW_RANGE);
}
