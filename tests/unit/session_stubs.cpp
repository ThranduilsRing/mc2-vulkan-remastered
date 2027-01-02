#include "Gates/preferences_legacy.h"
#include "doctest.h"
#include "mission_init_frame.h"
#include "objtype.h"
#include "package_chassis.h"
#include "terrain.h"
#include "resource_string_shims.h"
#include <cstdlib>
#include <cstring>
#include <optional>

// The FIT/heap spine is real; these are the surrounding session services used by the init phase.
MultiPlayer* NullSession::operator->() const noexcept { return nullptr; }
void MultiPlayer::destroy() {}   // the inline ~MultiPlayer calls it; test_mplayer_null deletes the constant
float loadProgress = 0;
CPrefs prefs;
long RandomNumber(long) { return 0; }
MechWarrior* MechWarrior::warriorList[MAX_WARRIORS] = {};
void MechWarrior::init(bool) {}
void MechWarrior::destroy() {}
MechWarrior::~MechWarrior() {}
void TacticalOrder::init() {}
void TacticalOrder::destroy() {}
void TargetPriorityList::init() {}
void TargetPriorityList::destroy() {}
void GameObjectManager::init() {}
void GameObjectManager::destroy() {}
GameObjectManager::GameObjectManager() { init(); }
GameObjectManager::~GameObjectManager() { destroy(); }
void ObjectTypeManager::destroy() {}
// mission_init_parts.cpp reads these through the single-player CSVFile lookup; with no table loaded the lookup is skipped.
PacketFilePtr ObjectTypeManager::objectFile = nullptr;
long ObjectTypeManager::bridgeTypeHandle = 0xFFFFFFFF;
void packageChassisEnsureRegistry(long, long) {}
const std::vector<mc2pkg::PackageChassis>& packageChassisAll() { static std::vector<mc2pkg::PackageChassis> none; return none; }
void ObjectType::operator delete(void*) {}
long ObjectType::init(FilePtr, unsigned long) { return NO_ERR; }
void ObjectType::destroy() {}
GameObjectPtr ObjectType::createInstance() { return nullptr; }
bool ObjectType::handleCollision(GameObjectPtr, GameObjectPtr) { return false; }
bool ObjectType::handleDestruction(GameObjectPtr, GameObjectPtr) { return false; }

// Object-table fixtures provide session services; archive validation remains production code.
void GameObject::init(bool) {}
void GameObject::destroy() {}
void GameObject::verifyAppearanceView(std::string_view) {}
void GameObject::operator delete(void*) {}
void GameObject::getBlockAndVertexNumber(int&, int&) {}
ObjectTypePtr GameObject::getObjectType() { return nullptr; }
void GameObject::init(bool, ObjectTypePtr) {}
glm::vec3 GameObject::relativePosition(float, float, unsigned long) { return {}; }
void GameObject::setPosition(const glm::vec3&, bool) {}
void GameObject::setExists(bool set) { setFlag(OBJECT_FLAG_EXISTS, set); }
float GameObject::distanceFrom(glm::vec3) { return 0; }
long GameObject::cellDistanceFrom(glm::vec3) { return 0; }
long GameObject::cellDistanceFrom(GameObjectPtr) { return 0; }
long GameObject::getLineOfSightNodes(long, long, long*) { return 0; }
bool GameObject::lineOfSight(glm::vec3) { return false; }
bool GameObject::lineOfSight(GameObjectPtr, float) { return false; }
float GameObject::relFacingTo(glm::vec3, long) { return 0; }
float GameObject::getExtentRadius() { return 0; }
void GameObject::setExtentRadius(float) {}
bool GameObject::canBeSeen_instr() const { return false; }
void GameObject::extractRenderView(mc2::render_view::RenderView&) {}
void GameObject::renderView(const mc2::render_view::RenderView&) {}
long GameObject::getCaptureBlocker(GameObjectPtr, GameObjectPtr*) { return 0; }
long GameObject::kill() { return 0; }
bool GameObject::onScreen() { return false; }
MechClass GameObject::getMechClass() { return {}; }
bool GameObject::isFriendly(GameObjectPtr) { return false; }
bool GameObject::isEnemy(GameObjectPtr) { return false; }
bool GameObject::isNeutral(GameObjectPtr) { return false; }
void GameObject::Save(PacketFilePtr, long) {}
namespace mc2verify {
bool Fail(const char*, int, const char*, const char*, ...) {
    FAIL("production Part initialization rejected the fixture FIT");
    return false;
}
}

float Terrain::worldUnitsMapSide = 1000;

void Mission::destroy(bool) {
    if (parts) std::free(parts);
    parts = nullptr;
    numParts = 0;
}
void AppearanceTypeList::destroy(void) {}

// The keyboard adapter is the only UI dependency of the real preferences IO TU (code/prefs_io.cpp); every unit target that links the
// archive needs it, so it lives with the other session stubs rather than in one test file.
#include <string>
#include <string_view>
int loadPreferenceHotKeys(std::string_view) { return 0; }
int savePreferenceHotKeys(std::string&) { return 0; }
unsigned long long preferenceHotKeysFingerprint() { return 0; }

// The scripted resource provider the production resource_strings.cpp links against (any selection of unit tests).
std::optional<std::size_t> gos_ResourceStringLength(HSTRRES handle, DWORD)
{
    return handle->present ? std::optional<std::size_t>(handle->text ? std::strlen(handle->text) : 0) : std::nullopt;
}

const char* __stdcall gos_GetResourceString(HSTRRES handle, DWORD id)
{
    ++handle->calls;
    handle->lastId = id;
    return handle->text;
}
