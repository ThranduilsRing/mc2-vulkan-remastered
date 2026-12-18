// Zero-extent / out-of-date decisions: a minimized window skips the frame and keeps the swapchain, everything else rebuilds.
#include "doctest.h"
#include "present_surface_policy.h"

using namespace mc2::present;

TEST_CASE("zero surface extent skips the frame")
{
	CHECK(decideSurfaceAction(false, true, 0, 0) == SurfaceAction::SkipFrame);
	CHECK(decideSurfaceAction(false, true, 0, 480) == SurfaceAction::SkipFrame);
	CHECK(decideSurfaceAction(false, true, 854, 0) == SurfaceAction::SkipFrame);
}

TEST_CASE("a real extent, an undefined extent, a failed query or an offscreen window proceed")
{
	CHECK(decideSurfaceAction(false, true, 854, 480) == SurfaceAction::Proceed);
	CHECK(decideSurfaceAction(false, true, kSurfaceExtentUndefined, kSurfaceExtentUndefined) == SurfaceAction::Proceed);
	CHECK(decideSurfaceAction(false, false, 0, 0) == SurfaceAction::Proceed);
	CHECK(decideSurfaceAction(true, true, 0, 0) == SurfaceAction::Proceed);
}

TEST_CASE("resize decision: apply, none, and a failed size is held until the drawable changes")
{
	CHECK(decideResize(1920, 1080, 2560, 1440, 0, 0) == ResizeAction::Apply);
	CHECK(decideResize(1920, 1080, 1920, 1080, 0, 0) == ResizeAction::None);
	CHECK(decideResize(1920, 1080, 2560, 1440, 2560, 1440) == ResizeAction::HoldFailed);   // refused size: no per-frame retry
	CHECK(decideResize(1920, 1080, 3840, 2160, 2560, 1440) == ResizeAction::Apply);        // a different request retries
	CHECK(decideResize(1920, 1080, 1920, 1080, 1920, 1080) == ResizeAction::None);         // back at the working size wins
}

TEST_CASE("clamp policy split: options apply resizes the physical window, boot/legacy requests keep it")
{
	const ScreenModePlan boot = planScreenMode(true, false, 2560, 1440, 800, 600);
	CHECK(boot.logicalW == 800); CHECK(boot.logicalH == 600); CHECK(boot.physW == 0); CHECK(boot.physH == 0);
	const ScreenModePlan opt = planScreenMode(true, true, 2560, 1440, 800, 600);
	CHECK(opt.logicalW == 800); CHECK(opt.logicalH == 600); CHECK(opt.physW == 2560); CHECK(opt.physH == 1440);
	const ScreenModePlan editor = planScreenMode(false, false, 1280, 720, 800, 600);
	CHECK(editor.logicalW == 1280); CHECK(editor.physW == 1280); CHECK(editor.physH == 720);
}
