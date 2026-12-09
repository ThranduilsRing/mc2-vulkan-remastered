#include"gosfxheaders.hpp"
#include "sim_overlap.h"
#include"fx_trace/fx_trace.h"
#include <algorithm>
#include <tracy/Tracy.hpp>          // Q2-S0 coarse CPU zones

// [B1 C16] (diagnostic) GOSFX_HEAP + GOSFX_CHILD counters
// Env-gated on MC2_GPU_PARTICLES=1. No-op when disabled.
// Hypotheses being differentiated:
//   H1: gosFX heap exhaustion via process-wide allocation growth.
//   H2: Effect::m_children leak on looped parents (creates > destroys).
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <mutex>
#include <vector>
#include "Gates/gate.h"
#include "mc2fmt.h"
#include "Platform/Memory.hpp"

namespace {
    std::atomic<long long> g_effectCreates{0};
    std::atomic<long long> g_effectDestroys{0};
    std::atomic<long long> g_effectAlivePeak{0};
    std::atomic<long long> g_effectAliveNow{0};

    // Every live effect made outside a CloneForDraw, for the render extract (CollectExecutedRoots). Made and freed on the
    // tick worker and on Main, so the table is locked; a draw clone never joins it.
    std::mutex g_registryMutex;
    std::vector<const gosFX::Effect*> g_registry;
    thread_local int t_cloning = 0;

    long long g_diagFrameCount = 0;
    bool      g_diagEnabledChecked = false;
    bool      g_diagEnabled = false;
    bool      g_diagAtexitRegistered = false;
    long long g_diagHeapPeakBytes = 0;

    void emit_diag_summary(std::string_view reason) {
        long long creates  = g_effectCreates.load();
        long long destroys = g_effectDestroys.load();
        long long peak     = g_effectAlivePeak.load();
        mc2::fmt::print_err("[GOSFX_CHILD v1] event=summary reason={} frames={:d} creates={:d} destroys={:d} delta={:d} max_alive={:d} peak_rss={:d}KB\n", reason, mc2::fmt::as_i64(g_diagFrameCount), mc2::fmt::as_i64(creates), mc2::fmt::as_i64(destroys), mc2::fmt::as_i64(creates - destroys), mc2::fmt::as_i64(peak), mc2::fmt::as_i64(g_diagHeapPeakBytes / 1024));
    }

    void diag_init_if_needed() {
        if (g_diagEnabledChecked) return;
        g_diagEnabledChecked = true;
        g_diagEnabled = mc2::gate::get<"MC2_GPU_PARTICLES_LOG">();
        if (g_diagEnabled && !g_diagAtexitRegistered) {
            g_diagAtexitRegistered = true;
            std::atexit([](){ emit_diag_summary("atexit"); });
            mc2::fmt::print_err("[INSTR v1] enabled: GOSFX_HEAP + GOSFX_CHILD counters (C16)\n");
        }
    }
}

namespace gosFX {
    void DiagFrameTick() {
        diag_init_if_needed();
        if (!g_diagEnabled) return;
        ++g_diagFrameCount;
        if ((g_diagFrameCount % 500) != 0) return;

        const auto memory = mc2::platform::QueryProcessMemory();
        const auto workingSet = static_cast<long long>(memory.workingSet);
        const auto pagefile = static_cast<long long>(memory.pagefile);
        g_diagHeapPeakBytes = (std::max)(g_diagHeapPeakBytes, workingSet);

        long long creates  = g_effectCreates.load();
        long long destroys = g_effectDestroys.load();
        long long alive    = g_effectAliveNow.load();
        long long peak     = g_effectAlivePeak.load();
        mc2::fmt::print_err("[GOSFX_HEAP v1] frame={:d} rss={:d}KB pagefile={:d}KB peakRss={:d}KB [GOSFX_CHILD v1] creates={:d} destroys={:d} delta={:d} alive={:d} max_alive={:d}\n", mc2::fmt::as_i64(g_diagFrameCount), mc2::fmt::as_i64(workingSet / 1024), mc2::fmt::as_i64(pagefile / 1024), mc2::fmt::as_i64(g_diagHeapPeakBytes / 1024), mc2::fmt::as_i64(creates), mc2::fmt::as_i64(destroys), mc2::fmt::as_i64(creates - destroys), mc2::fmt::as_i64(alive), mc2::fmt::as_i64(peak));
    }
}

//==========================================================================//
// File:	 gosFX_Effect.cpp												//
// Contents: Base gosFX::Effect Component									//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//############################################################################
//########################  EffectSpecification  #############################
//############################################################################

//------------------------------------------------------------------------------
//
gosFX::Event::Event(const Event& event)
{
	Check_Pointer(this);

	m_time = event.m_time;
	m_flags = event.m_flags;
	m_effectID = event.m_effectID;
	m_localToParent = event.m_localToParent;
}

//------------------------------------------------------------------------------
//
gosFX::Event::Event(
	Stuff::MemoryStream *stream,
	int gfx_version
)
{
	Check_Pointer(this);
	Check_Object(stream);

	*stream >> m_time >> m_flags >> m_effectID >> m_localToParent;
}

//------------------------------------------------------------------------------
//
gosFX::Event*
	gosFX::Event::Make(
		Stuff::MemoryStream *stream,
		int gfx_version
	)
{
	Check_Object(stream);

	Event *event = new Event(stream, gfx_version);

	return event;
}

//------------------------------------------------------------------------------
//
void
	gosFX::Event::Save(Stuff::MemoryStream *stream)
{
	Check_Object(this);
	*stream << m_time << m_flags << m_effectID << m_localToParent;
}

//############################################################################
//########################  EffectSpecification  #############################
//############################################################################

//------------------------------------------------------------------------------
//
gosFX::Effect__Specification::Effect__Specification(
	Stuff::RegisteredClass::ClassID class_id,
	Stuff::MemoryStream *stream,
	int gfx_version
)
{
	Check_Pointer(this);
	Check_Object(stream);

	if (gfx_version < 9)
	{
		STOP(("This version of gosFX is no longer supported"));
		return;
	}

	//
	//--------------
	// Read the name
	//--------------
	//
	m_class = class_id;
	*stream >> m_name;

	//
	//--------------------------------------------------------------------
	// Read the events.  If we are using an array, no events will be saved
	//--------------------------------------------------------------------
	//
	unsigned event_count;
	*stream >> event_count;
	m_events.reserve(event_count);
	while (event_count-- > 0)
	{
		Event *event = Event::Make(stream, gfx_version);
		Register_Object(event);
		m_events.emplace_back(event);
	}

	//
	//--------------------------------------------------------
	// Load the curves, variances, and MLRState if appropriate
	//--------------------------------------------------------
	//
	m_lifeSpan.Load(stream, gfx_version);
	m_minimumChildSeed.Load(stream, gfx_version);
	m_maximumChildSeed.Load(stream, gfx_version);
	m_state.Load(stream, MidLevelRenderer::ReadMLRVersion(stream));
	if (gfx_version < 14)
	{
		m_state.SetRenderPermissionMask(
			m_state.GetRenderPermissionMask() | MidLevelRenderer::MLRState::TextureMask
		);
	}
	if (
		m_state.GetAlphaMode() != MidLevelRenderer::MLRState::OneZeroMode
		&& m_state.GetPriority() < MidLevelRenderer::MLRState::AlphaPriority
	)
		m_state.SetPriority(MidLevelRenderer::MLRState::AlphaPriority);
}

//------------------------------------------------------------------------------
//
gosFX::Effect__Specification::Effect__Specification(
	Stuff::RegisteredClass::ClassID class_id
)
{
	Check_Pointer(this);
	m_class = class_id;
}

//------------------------------------------------------------------------------
//
gosFX::Effect__Specification::~Effect__Specification()
{
	Check_Pointer(this);
}

//------------------------------------------------------------------------------
//
gosFX::Effect__Specification*
	gosFX::Effect__Specification::Make(
		Stuff::MemoryStream *stream,
		int gfx_version
	)
{
	Check_Object(stream);

	Effect__Specification *spec =
		new gosFX::Effect__Specification(EffectClassID, stream, gfx_version);

	return spec;
}

//------------------------------------------------------------------------------
//

void 
	gosFX::Effect__Specification::BuildDefaults()
{

	Check_Object(this);
	
	m_lifeSpan.SetCurve(1.0f);
	m_minimumChildSeed.SetCurve(0.0f);
	m_maximumChildSeed.SetCurve(1.0f);
}


//------------------------------------------------------------------------------
//

bool gosFX::Effect__Specification::IsDataValid(bool fix_data)
{
    Check_Object(this);
    Stuff::Scalar minv,maxv;
    m_lifeSpan.ExpensiveComputeRange(&minv,&maxv);
    if(minv<0.0f)
    {
        if(fix_data)
        {
            m_lifeSpan.SetCurve(1.0f);
            PAUSE(("Warning: Curve \"lifespan\" in Effect \"%s\" Is Out of Range and has been Reset",static_cast<char *>(m_name)));

        }
        else 
            return false;
    }

    return true;
}

//------------------------------------------------------------------------------
//
gosFX::Effect__Specification*
	gosFX::Effect__Specification::Create(
		Stuff::MemoryStream *stream,
		int gfx_version
	)
{
	Check_Object(stream);
	Stuff::RegisteredClass::ClassID class_id;
	*stream >> class_id;
	gosFX::Effect::ClassData* class_data =
		Cast_Pointer(
			gosFX::Effect::ClassData*,
			Stuff::RegisteredClass::FindClassData(class_id)
		);
	Check_Object(class_data);
	Check_Pointer(class_data->specificationFactory);
	gosFX::Effect__Specification *spec =
		(*class_data->specificationFactory)(stream, gfx_version);
	Register_Object(spec);
	return spec;
}

//------------------------------------------------------------------------------
//
void
	gosFX::Effect__Specification::Save(Stuff::MemoryStream *stream)
{
	Check_Object(this);
	*stream << m_class << m_name;
	unsigned count = static_cast<unsigned>(m_events.size());
	*stream << count;
	for (const std::unique_ptr<Event>& event : m_events)
	{
		Check_Object(event.get());
		event->Save(stream);
	}
	m_lifeSpan.Save(stream);
	m_minimumChildSeed.Save(stream);
	m_maximumChildSeed.Save(stream);
	MidLevelRenderer::WriteMLRVersion(stream);
	m_state.Save(stream);
}

//------------------------------------------------------------------------------
//
void
	gosFX::Effect__Specification::Copy(Effect__Specification *spec)
{
	Check_Object(this);
	Check_Object(spec);

	Verify(spec->m_class == m_class);
	m_name = spec->m_name;

	//
	//----------------------------------------------
	// Copy the events after delete our current ones
	//----------------------------------------------
	//
	m_events.clear();
	for (const std::unique_ptr<Event>& event : spec->m_events)
	{
		Check_Object(event.get());
		Event *new_event = new Event(*event);
		Register_Object(new_event);
		AdoptEvent(new_event);
	}

	//
	//---------------------------------------------------
	// Now copy the curves, variance modes, and MLR state
	//---------------------------------------------------
	//
	m_lifeSpan = spec->m_lifeSpan;
	m_minimumChildSeed = spec->m_minimumChildSeed;
	m_maximumChildSeed = spec->m_maximumChildSeed;
	m_state = spec->m_state;

}

//------------------------------------------------------------------------------
//
void
	gosFX::Effect__Specification::AdoptEvent(Event *event)
{
	Check_Object(this);
	Check_Object(event);
	Verify(event->m_time >= 0.0f && event->m_time <= 1.0f);

	//
	//-----------------------------------------------------------
	// The event must be inserted into the chain in order of time
	//-----------------------------------------------------------
	//
	// A linear scan, not a binary search: a loaded chain may be unsorted, and this is where the chain put it.
	const auto later = std::find_if(m_events.begin(), m_events.end(),
		[event](const std::unique_ptr<Event>& insert) { return insert->m_time > event->m_time; });
	m_events.emplace(later, event);
}

//############################################################################
//##############################   gosFX::Effect  ###################################
//############################################################################

gosFX::Effect::ClassData*
	gosFX::Effect::DefaultData = nullptr;

//------------------------------------------------------------------------------
//
void
	gosFX::Effect::InitializeClass()
{
	Verify(!DefaultData);
	DefaultData =
		new ClassData(
			EffectClassID,
			"gosFX::Effect",
			RegisteredClass::DefaultData,
			&Make,
			&Specification::Make
		);
	Register_Object(DefaultData);
}

//------------------------------------------------------------------------------
//
void
	gosFX::Effect::TerminateClass()
{
	Unregister_Object(DefaultData);
	delete DefaultData;
	DefaultData = nullptr;
}

//~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
//
gosFX::Effect::Effect(
	ClassData *class_data,
	Specification *spec,
	unsigned flags
):
	RegisteredClass(class_data),
	m_event(0)
{
	Check_Pointer(this);
	Check_Object(spec);
	m_specification = spec;
	m_age = 0.0f;
	m_flags = flags;
	m_lastRan = -1.0f;
	m_localToParent = glm::mat4(1.0f);

	if (!t_cloning)
	{
		std::lock_guard<std::mutex> lock(g_registryMutex);
		m_registryIndex = g_registry.size();
		g_registry.push_back(this);
	}

	// [B1 C16] (diagnostic) Effect create counter — increments for every
	// gosFX::Effect subclass via base ctor. Env-gated read inside DiagFrameTick.
	if (!t_cloning)
	{
		long long now = ++g_effectAliveNow;
		++g_effectCreates;
		long long prevPeak = g_effectAlivePeak.load();
		while (now > prevPeak &&
		       !g_effectAlivePeak.compare_exchange_weak(prevPeak, now)) {}
	}
}


//------------------------------------------------------------------------------
//
gosFX::Effect::~Effect()
{
	Check_Object(this);
	if (m_registryIndex != ~size_t{0})
	{
		std::lock_guard<std::mutex> lock(g_registryMutex);
		const Effect* last = g_registry.back();
		g_registry[m_registryIndex] = last;
		const_cast<Effect*>(last)->m_registryIndex = m_registryIndex;
		g_registry.pop_back();
	}
	m_children.clear();

	// [B1 C16] (diagnostic) Effect destroy counter: a finished child released in
	// Execute and the children cleared above both end in this dtor.
	if (!m_drawClone)
	{
		--g_effectAliveNow;
		++g_effectDestroys;
	}
}

//------------------------------------------------------------------------------
//
gosFX::Effect*
	gosFX::Effect::Make(
		Specification *spec,
		unsigned flags
	)
{
	Check_Object(spec);

	Effect *effect = new gosFX::Effect(DefaultData, spec, flags);

	return effect;
}

//------------------------------------------------------------------------------
//
void
	gosFX::Effect::TestInstance() const
{
	Verify(IsDerivedFrom(DefaultData));
}

//------------------------------------------------------------------------------
//
void
	gosFX::Effect::Start(ExecuteInfo *info)
{
	Check_Object(this);
	Check_Pointer(info);

	// C10: per-ClassID per-Start-event counter (env-gated, default-off).
	// Plan v6 §B1 C10: classify gosFX ClassID distribution in stock content
	// to determine whether C8/C9's 4 routed primitive types (Card/Point/
	// Shard/Tube) actually dominate, or whether the deferred B2 types
	// (Pert/Shape/ShapeCloud/Debris/EffectCloud) do.
	if (m_specification)
	{
		FX_TRACE_CLASS(m_specification->GetClassID(),
		               m_specification->m_name);
	}

	//
	//---------------------------------------------------------------------
	// Don't override m_lastran if we are issuing a Start command while the
	// effect is already running
	//---------------------------------------------------------------------
	//
	if (!IsExecuted() || m_lastRan == -1.0)
		m_lastRan = info->m_time;
	SetExecuteOn();

	//
	//-------------------------------------------
	// If no seed was provided, pick one randomly
	//-------------------------------------------
	//
	m_seed = (info->m_seed == -1.0f) ? Stuff::Random::GetFraction() : info->m_seed;
	Verify(m_seed >= 0.0f && m_seed <= 1.0f);

	//
	//--------------------------------------------------------------------
	// Figure out how long the emitter will live and its initial age based
	// upon the effect seed
	//--------------------------------------------------------------------
	//
	Check_Object(m_specification);
	if (info->m_age == -1.0f)
	{
		Stuff::Scalar lifetime =
			m_specification->m_lifeSpan.ComputeValue(m_seed, 0.0f);
		Min_Clamp(lifetime, 0.033333f);
		m_ageRate = 1.0f / lifetime;
		m_age = 0;
	}
	else
	{
		m_age = info->m_age;
		m_ageRate = info->m_ageRate;
		Verify(m_age >= 0.0f && m_age <= 1.0f);
	}

	//
	//--------------------
	// Set up the matrices
	//--------------------
	//
	Check_Object(info->m_parentToWorld);
	m_localToWorld = m_localToParent * *info->m_parentToWorld;

	//
	//-------------------------
	// Set up the event pointer
	//-------------------------
	//
	m_event = 0;
	if (mc2::gate::get<"MC2_GPU_PARTICLES_LOG">())
	{
		mc2::fmt::print_err("[VFX_BIRTH v1] spec={} time={:.9f} age={:.9f} seed={:.9f} stream={} algorithm={} version={} initial={} state={} draws={} legacy_draws={}\n",
			mc2::fmt::safe(static_cast<const char*>(m_specification->m_name)),
			static_cast<double>(info->m_time), static_cast<double>(m_age), static_cast<double>(m_seed),
			"legacy", "legacy-table", 0u, 0u, 0u, 0ull,
			Stuff::Random::GetDrawCount());
	}
}

//------------------------------------------------------------------------------
//
bool gosFX::Effect::Execute(ExecuteInfo *info)
{
	Check_Object(this);
	Check_Pointer(info);
	Verify(IsExecuted());

	// Q2-S0 instrumentation only (no behavior change). Coarse Tracy zone +
	// inclusive-cycle bucket for the per-effect base Execute.
	ZoneScopedN("gosFX.Effect.Execute");

	//
	//-----------------------------------------------------
	// If a new seed is provided, override the current seed
	//-----------------------------------------------------
	//
	if (info->m_seed != -1.0f)
	{
		Verify(info->m_seed>=0.0f && info->m_seed<1.0f);
		m_seed = info->m_seed;
	}

	//
	//--------------------------------------------
	// Figure out the new age and clear the bounds
	//--------------------------------------------
	//
	Stuff::Scalar age =
		m_age + static_cast<Stuff::Scalar>(info->m_time - m_lastRan) * m_ageRate;
	Verify(age >= 0.0f && age >= m_age);
	*info->m_bounds = mc2::math::Obb();

	//
	//--------------------------------
	// Update the effectToWorld matrix
	//--------------------------------
	//
	Check_Object(info->m_parentToWorld);
	m_localToWorld = m_localToParent * *info->m_parentToWorld;

	//
	//--------------------------------------------------
	// Check to see if the top event needs to be handled
	//--------------------------------------------------
	//
	Check_Object(m_specification);
	const std::vector<std::unique_ptr<Event>>& events = m_specification->m_events;
	while (m_event < events.size())
	{
		const Event* event = events[m_event].get();
		Check_Object(event);
		if (event->m_time > m_age)
			break;

		//
		//-------------------------------------------------------------
		// This event needs to go, so spawn and bump the effect pointer
		//-------------------------------------------------------------
		//
		unsigned flags = ExecuteFlag;
		if ((event->m_flags&SimulationModeMask) == ParentSimulationMode)
		{
			Verify((m_flags&SimulationModeMask) != ParentSimulationMode);
			flags |= m_flags&SimulationModeMask;
		}
		else
			flags |= event->m_flags&SimulationModeMask;

		EffectPtr owned{
			EffectLibrary::Instance->MakeEffect(
				event->m_effectID,
				flags
			)};
		Effect* effect = owned.get();
		effect->m_isChild = true;
		Register_Object(effect);
		m_children.push_back(std::move(owned));
		++m_event;

		//
		//---------------------------------------------
		// Now set the info for starting the new effect
		//---------------------------------------------
		//
		effect->m_localToParent = event->m_localToParent;
		Stuff::Scalar min_seed =
			m_specification->m_minimumChildSeed.ComputeValue(m_age, m_seed);
		Stuff::Scalar seed_range =
			m_specification->m_maximumChildSeed.ComputeValue(m_age, m_seed) - min_seed;
		Stuff::Scalar seed =
			Stuff::Random::GetFraction()*seed_range + min_seed;
		Clamp(seed, 0.0f, 1.0f);
		ExecuteInfo
			local_info(
				info->m_time,
				&m_localToWorld,
				nullptr,
				seed
			);
		effect->Start(&local_info);
	}

	//
	//------------------------------------------------------------
	// Execute all the children.  If any of them finish, kill them
	//------------------------------------------------------------
	//
	mc2::math::Obb child_obb = mc2::math::Obb();
	ExecuteInfo
		child_info(
			info->m_time,
			&m_localToWorld,
			&child_obb
		);
	child_info.m_bounds = &child_obb;
	bool released = false;
	for (EffectPtr& child : m_children)
	{
		Check_Object(child.get());
		if (!child->Execute(&child_info))
		{
			Unregister_Object(child.get());
			child.reset();
			released = true;
		}

		//
		//--------------------------------------------------------------
		// Merge the bounding sphere of the child into the bounds of the
		// parent
		//--------------------------------------------------------------
		//
		mc2::math::Obb parent_bounds;
		parent_bounds = mc2::math::multiply(child_obb, m_localToParent);
		(*info->m_bounds) = mc2::math::unite(*info->m_bounds, parent_bounds);
	}
	if (released)
		std::erase(m_children, nullptr);

	Check_Object(info->m_bounds);

	//
	//----------------------------------------------------------------------
	// Set the new time, then if we have run the course of the effect, start
	// over if we loop, otherwise wait for our children to finish before
	// killing ourselves
	//----------------------------------------------------------------------
	//
	m_lastRan = info->m_time;
	m_age = age;
	if (m_age >= 1.0f)
	{
		if (IsLooped())
			Start(info);
		else if (HasFinished())
			Kill();
	}

	//
	//----------------------------------
	// Tell our parent if we need to die
	//----------------------------------
	//
	return IsExecuted();
}

//------------------------------------------------------------------------------
//
void gosFX::Effect::Stop()
{
	Check_Object(this);

	//
	//------------------------------------
	// Stop the children then stop ourself
	//------------------------------------
	//
	m_age = 1.0f;
	Check_Object(m_specification);
	m_event = m_specification->m_events.size();
}

//------------------------------------------------------------------------------
//
void gosFX::Effect::Kill()
{
	Check_Object(this);

	//
	//------------------------------------
	// Kill the children then kill ourself
	//------------------------------------
	//
	for (const EffectPtr& child : m_children)
	{
		Check_Object(child.get());
		child->Kill();
	}
	SetExecuteOff();
}

//------------------------------------------------------------------------------
//
void gosFX::Effect::Draw(DrawInfo *info) const
{
	if (!m_drawClone)
	{
		// The frame drew-from copy taken at the render extract: no live particle state is read while the tick runs.
		if (s_drawCloneLookup)
			if (const Effect* clone = s_drawCloneLookup(this))
			{
				clone->DrawImpl(info);
				return;
			}
		{   // DIAG (sep-fx): why this live effect had no clone
			static const bool diag = std::getenv("SEP_FX_DIAG") != nullptr;
			static std::atomic<int> logged{0};
			static std::atomic<long> byKind[4]{};
			if (diag) {
				const int kind = m_isChild ? 3 : (m_registryIndex == ~size_t{0} ? 2 : ((m_flags & ExecuteFlag) ? 1 : 0));
				const long n = ++byKind[kind];
				if (logged.fetch_add(1) < 40 || n % 500 == 0)
					std::fprintf(stderr, "[SEP_FX_DIAG] fallback kind=%s n=%ld spec=%s age=%.3f\n",
						kind == 0 ? "registered_not_executing" : kind == 1 ? "executing_no_clone(spawned_after_extract)" : kind == 2 ? "unregistered_root" : "child_of_unclone",
						n, m_specification ? static_cast<const char*>(m_specification->m_name) : "(no_spec)", static_cast<double>(m_age));
			}
		}
		mc2::overlap::assertSimQuiescent("draw:gosFX::Effect::Draw");   // [SIM-OFFPATH-2 audit] a live effect read inside draw_screen
	}
	DrawImpl(info);
}

void gosFX::Effect::DrawImpl(DrawInfo *info) const
{
	Check_Object(this);
	Check_Pointer(info);

	// fx_trace v1: per-spec-name draw-invocation counter (env-gated, default-off).
	// Per plan v6 §1: nonzero under A2 default-on (Effect::Draw runs to
	// completion; only the 4 MLR work-leaves no-op downstream).
	FX_TRACE_DRAW(m_specification ? static_cast<const char*>(m_specification->m_name) : "(no_spec)");

	//
	//-------------------------------------
	// Make sure all the children get drawn
	//-------------------------------------
	//
	DrawInfo new_info;
	Check_Object(m_specification);
	new_info.m_state.Combine(info->m_state, m_specification->m_state);
	glm::mat4 local_to_world;
	local_to_world = m_localToParent * *info->m_parentToWorld;
	new_info.m_parentToWorld = &local_to_world;
	new_info.m_clipper = info->m_clipper;
	new_info.m_clippingFlags = info->m_clippingFlags;
	for (const EffectPtr& child : m_children)
	{
		Check_Object(child.get());
		child->Draw(&new_info);
	}
}

//------------------------------------------------------------------------------
//
gosFX::EffectPtr gosFX::Effect::CloneForDraw() const
{
	Check_Object(this);
	// The class factory builds the same layout (particle arrays sized by the spec); CopyDrawState then overwrites its state.
	// A clone is private to the frame: it never joins the live-effect table and never counts in the effect diagnostics.
	auto* classData = static_cast<Effect__ClassData*>(GetClassData());
	++t_cloning;
	EffectPtr copy{classData->effectFactory(m_specification, m_flags)};
	copy->m_drawClone = true;
	copy->CopyDrawState(*this);
	--t_cloning;
	return copy;
}

// Render extract: the executed top-level effects. Taken under the lock, cloned outside it.
void gosFX::Effect::CollectExecutedRoots(std::vector<const Effect*>& out)
{
	std::lock_guard<std::mutex> lock(g_registryMutex);
	for (const Effect* effect : g_registry)
		if (!effect->m_isChild)   // every root, executing or not: the draw also reaches a finished effect that is not yet destroyed
			out.push_back(effect);
}

void gosFX::Effect::CopyDrawState(const Effect& src)
{
	m_localToWorld = src.m_localToWorld;
	m_localToParent = src.m_localToParent;
	m_lastRan = src.m_lastRan;
	m_age = src.m_age;
	m_ageRate = src.m_ageRate;
	m_seed = src.m_seed;
	m_flags = src.m_flags;
	m_event = src.m_event;
	m_children.clear();
	m_children.reserve(src.m_children.size());
	for (const EffectPtr& child : src.m_children)
		m_children.push_back(child->CloneForDraw());
}

//------------------------------------------------------------------------------
//
bool gosFX::Effect::HasFinished()
{
	Check_Object(this);

	//
	//-------------------------------------------------------------------------
	// An effect is not finished if it is executing and its life hasn't expired
	//-------------------------------------------------------------------------
	//
	if (IsExecuted() && m_age < 1.0f)
		return false;

	//
	//-----------------------------------------------
	// It is also not finished if it has any children
	//-----------------------------------------------
	//
	return m_children.empty();
}

//#############################################################################
//##########################    gosFX::Effect__ClassData    ##########################
//#############################################################################

void
	gosFX::Effect__ClassData::TestInstance()
{
	Verify(IsDerivedFrom(gosFX::Effect::DefaultData));
}

// Execute/Draw split step 1: Draw must stay const on every effect type so it
// cannot write effect state (mutation belongs in Execute).
template <class T>
concept DrawIsConst = requires(const T& t, gosFX::Effect::DrawInfo* info) { t.Draw(info); };
static_assert(DrawIsConst<gosFX::Effect>, "gosFX::Effect::Draw must be const");
static_assert(DrawIsConst<gosFX::Tube>, "gosFX::Tube::Draw must be const");
static_assert(DrawIsConst<gosFX::Shape>, "gosFX::Shape::Draw must be const");
static_assert(DrawIsConst<gosFX::CardCloud>, "gosFX::CardCloud::Draw must be const");
