// What a quick load does when the save is refused after the running mission was already taken down.
#pragma once

enum class AfterRefusal { reloadUndo, splash };

// The mission as it stood before the load is the only way back: it counts only when it was written and validated, and a load of
// that very file never looks for a second one.
constexpr AfterRefusal afterTeardownRefusal(bool undoWritten, bool loadingUndo)
{
	return undoWritten && !loadingUndo ? AfterRefusal::reloadUndo : AfterRefusal::splash;
}
