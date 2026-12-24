//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include"gosfxheaders.hpp"
#include"fx/fx_format.h"	// gfx_signature
DEFINE_TIMER(gosFX, Animation_Time);
DEFINE_TIMER(gosFX, Draw_Time);
DWORD
	gosFX::Point_Count,
	gosFX::Shard_Count,
	gosFX::Pert_Count,
	gosFX::Card_Count,
	gosFX::Shape_Count,
	gosFX::Profile_Count;

static glm::mat4
	Effect_Into_Motion_data = glm::mat4(1.0f),
	Effect_Against_Motion_data = glm::mat4(1.0f);
const glm::mat4&
	gosFX::Effect_Into_Motion = Effect_Into_Motion_data;
const glm::mat4&
	gosFX::Effect_Against_Motion = Effect_Against_Motion_data;

//-----------------------------------------------------------------------------
//
void
	gosFX::InitializeClasses()
{
	Verify(FirstFreegosFXClassID <= Stuff::LastgosFXClassID);

	Effect::InitializeClass();
	ParticleCloud::InitializeClass();
	PointCloud::InitializeClass();
	SpinningCloud::InitializeClass();
	ShardCloud::InitializeClass();
	ShapeCloud::InitializeClass();
	PertCloud::InitializeClass();
	CardCloud::InitializeClass();
	EffectCloud::InitializeClass();
	Singleton::InitializeClass();
	Card::InitializeClass();
	Shape::InitializeClass();
	Tube::InitializeClass();
	DebrisCloud::InitializeClass();
	PointLight::InitializeClass();

	EffectLibrary::InitializeClass();

	Effect_Into_Motion_data[1][1] = 0.0f;
	Effect_Into_Motion_data[2][1] = 1.0f;
	Effect_Into_Motion_data[1][2] = -1.0f;
	Effect_Into_Motion_data[2][2] = 0.0f;

	Effect_Against_Motion_data[1][1] = 0.0f;
	Effect_Against_Motion_data[2][1] = -1.0f;
	Effect_Against_Motion_data[1][2] = 1.0f;
	Effect_Against_Motion_data[2][2] = 0.0f;


	StatisticFormat("");
	StatisticFormat("gosFX");
	StatisticFormat("=====");
	StatisticFormat("");

	Initialize_Timer(Animation_Time, "Animation Time");
	Initialize_Timer(Draw_Time, "Draw Time");

	AddStatistic("Points", "prims", gos_DWORD, &Point_Count, Stat_AutoReset);
	AddStatistic("Shards", "prims", gos_DWORD, &Shard_Count, Stat_AutoReset);
	AddStatistic("Perts", "prims", gos_DWORD, &Pert_Count, Stat_AutoReset);
	AddStatistic("Cards", "prims", gos_DWORD, &Card_Count, Stat_AutoReset);
	AddStatistic("Shapes", "prims", gos_DWORD, &Shape_Count, Stat_AutoReset);
	AddStatistic("Profiles", "prims", gos_DWORD, &Profile_Count, Stat_AutoReset);
}

//-----------------------------------------------------------------------------
//
void
	gosFX::TerminateClasses()
{
	// make sure these were actually initialized
	if ( !DebrisCloud::DefaultData )
		return;

	EffectLibrary::TerminateClass();

	PointLight::TerminateClass();
	DebrisCloud::TerminateClass();
	Tube::TerminateClass();
	Shape::TerminateClass();
	Card::TerminateClass();
	Singleton::TerminateClass();
	EffectCloud::TerminateClass();
	CardCloud::TerminateClass();
	PertCloud::TerminateClass();
	ShapeCloud::TerminateClass();
	ShardCloud::TerminateClass();
	SpinningCloud::TerminateClass();
	PointCloud::TerminateClass();
	ParticleCloud::TerminateClass();
	Effect::TerminateClass();
}

//~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
//
int
	gosFX::ReadGFXVersion(Stuff::MemoryStream *erf_stream)
{
	Check_Object(erf_stream);

	std::uint32_t signature = 0;
	erf_stream->ReadBytes(&signature, sizeof signature);
	Verify(signature == mc2::fx::gfx_signature);
	std::int32_t version = 0;
	erf_stream->ReadBytes(&version, sizeof version);
	if (version > CurrentGFXVersion)
		STOP(("Application must be rebuilt to use this version of GFX data"));
	return version;
}

//~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
//
void
	gosFX::WriteGFXVersion(Stuff::MemoryStream *erf_stream)
{
	Check_Object(erf_stream);
	*erf_stream << mc2::fx::gfx_signature << std::int32_t{CurrentGFXVersion};
}
