// After a refusal past the teardown the way back is the undo file, and only when one exists and is not the file being loaded.
#include "doctest.h"
#include "code/load_undo.h"

TEST_CASE("afterTeardownRefusal: reload only a written undo that is not the load itself")
{
	CHECK(afterTeardownRefusal(true, false) == AfterRefusal::reloadUndo);
	CHECK(afterTeardownRefusal(true, true) == AfterRefusal::splash);
	CHECK(afterTeardownRefusal(false, false) == AfterRefusal::splash);
	CHECK(afterTeardownRefusal(false, true) == AfterRefusal::splash);
}
