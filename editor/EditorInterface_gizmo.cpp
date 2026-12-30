#include "EditorInterface_internal.h"
#include "../3rdparty/ImGuizmo/ImGuizmo.h"
#include "diagnostic_trace.h"
#include "../3rdparty/glm/glm/gtc/matrix_transform.hpp"
#include "../3rdparty/glm/glm/gtc/type_ptr.hpp"
#include <memory>
#include <vector>

namespace {
ImGuizmo::OPERATION operation = ImGuizmo::TRANSLATE;
bool local = false, snap = true, changed = false, objectHovered = false;
struct GizmoObjectStart { EditorObject* object; glm::vec3 position; float yaw; };
std::vector<GizmoObjectStart> dragObjects;
std::unique_ptr<ModifyBuildingAction> dragAction;
glm::mat4 dragStart(1.f), manipulated(1.f);
ImVec2 cubeMin, cubeMax;
}

void EditorInterface::setGizmoOperation(int key)
{
	if (currentBrushID != IDS_SELECT || dragAction) return;
	if (key == KEY_W) operation = ImGuizmo::TRANSLATE;
	if (key == KEY_E) operation = ImGuizmo::ROTATE_Z;
}

bool EditorInterface::gizmoWantsMouse()
{
	if (!ImGui::GetCurrentContext()) return false;
	return ImGuizmo::IsUsingAny() || objectHovered ||
		ImGui::IsMouseHoveringRect(cubeMin, cubeMax, false);
}

bool EditorGizmoWantsMouse() { return EditorInterface::gizmoWantsMouse(); }

void EditorInterface::beginGizmoDrag()
{
	dragObjects.clear();
	dragAction = std::make_unique<ModifyBuildingAction>();
	for (EditorObject* obj : EditorObjectMgr::instance()->getSelectedObjectList()) {
		if (!obj || !obj->appearance() || obj->getForestID() != -1) continue;
		dragObjects.push_back({obj, obj->getPosition(), obj->appearance()->rotation});
		dragAction->addBuildingInfo(*obj);
	}
	changed = false;
}

void EditorInterface::updateGizmoDrag(const glm::mat4& delta)
{
	if (!dragAction) return;
	const float yaw = glm::degrees(atan2f(delta[0][1], delta[0][0]));
	for (const GizmoObjectStart& item : dragObjects) {
		const glm::vec3 p = glm::vec3(delta * glm::vec4(item.position, 1.f));
		if (applyObjectTransform(item.object, p.x, p.y, item.yaw + yaw, dragAction.get()) &&
			(glm::length(p - item.position) > .001f || fabsf(yaw) > .001f)) changed = true;
	}
}

void EditorInterface::endGizmoDrag()
{
	if (dragAction && changed) {
		dragAction->updateNotedObjectPositions();
		undoMgr.AddAction(dragAction.release());
	} else dragAction.reset();
	dragObjects.clear();
}

void EditorInterface::renderGizmo()
{
	if (!eye || !land || !EditorObjectMgr::instance()) return;
	ImGuizmo::BeginFrame();
	objectHovered = false;
	int x, y, w, h;
	GuiRuntime::EditorSceneRect(x, y, w, h);
	if (w < 120 || h < 120) return;
	ImGuizmo::SetRect(float(x), float(y), float(w), float(h));
	ImGuizmo::SetOrthographic(!eye->getUsePerspective());
	// Engine matrices are row-vector products. ImGuizmo consumes column-major
	// column-vector matrices. worldToViewGL includes the MC2 axis conversion,
	// so object positions and deltas stay in raw MC2 world coordinates (Z up).
	glm::mat4 view = glm::transpose(eye->worldToViewGL());
	const glm::mat4 projection = glm::transpose(eye->cameraToClipGL_const());
	const auto selection = EditorObjectMgr::instance()->getSelectedObjectList();
	glm::vec3 center(0.f);
	int count = 0;
	float yaw = 0.f;
	float angleStep = 45.f;
	for (EditorObject* obj : selection) {
		if (!obj || !obj->appearance() || obj->getForestID() != -1) continue;
		center += obj->getPosition();
		yaw = obj->appearance()->rotation;
		if (obj->getSpecialType() == EditorObjectMgr::WALL || EditorObjectMgr::instance()->getFitID(obj->getID()) == 33)
			angleStep = 90.f;
		++count;
	}
	if (currentBrushID == IDS_SELECT && count) {
		center /= float(count);
		if (!dragAction) {
			manipulated = glm::translate(glm::mat4(1.f), center);
			manipulated = glm::rotate(manipulated, glm::radians(yaw), glm::vec3(0, 0, 1));
			dragStart = manipulated;
		}
		const float step = operation == ImGuizmo::TRANSLATE ? Terrain::worldUnitsPerCell : angleStep;
		const float steps[3] = {step, step, step};
		// Placement remains terrain-locked: expose XY translation and yaw only.
		const auto op = operation == ImGuizmo::TRANSLATE
			? ImGuizmo::OPERATION(ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y) : operation;
		const auto before = manipulated;
		ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(projection),
			op, local ? ImGuizmo::LOCAL : ImGuizmo::WORLD, glm::value_ptr(manipulated),
			nullptr, snap ? steps : nullptr);
		objectHovered = ImGuizmo::IsOver();
		if (ImGuizmo::IsUsing() && !dragAction) beginGizmoDrag();
		if (manipulated != before && dragAction) updateGizmoDrag(manipulated * glm::inverse(dragStart));
	}
	if (dragAction && !ImGuizmo::IsUsing()) endGizmoDrag();

	// The cube uses render coordinates (Y up). Only its requested orientation is
	// applied through existing camera APIs; its computed position is discarded.
	glm::mat4 cubeView = glm::transpose(eye->worldToCameraGL());
	const glm::mat4 oldCubeView = cubeView;
	cubeMin = ImVec2(float(x + w - 110), float(y + 10));
	cubeMax = ImVec2(cubeMin.x + 100.f, cubeMin.y + 100.f);
	glm::mat4 cubeObject(1.f);
	ImGuizmo::ViewManipulate(glm::value_ptr(cubeView), glm::value_ptr(projection),
		ImGuizmo::TRANSLATE, ImGuizmo::WORLD, glm::value_ptr(cubeObject),
		eye->getCameraAltitude(), cubeMin, ImVec2(100, 100), 0x70303030);
	if (cubeView != oldCubeView) {
		const float handedness = projection[2][3] < 0.f ? 1.f : -1.f;
		const glm::vec3 back = glm::normalize(glm::vec3(glm::inverse(cubeView)[2])) * handedness;
		const float pitch = glm::degrees(asinf(std::clamp(back.y, -1.f, 1.f)));
		const float heading = glm::degrees(atan2f(back.x, back.z));
		eye->setCameraRotation(heading, heading);
		eye->tiltValue(std::min(pitch, Camera::MAX_PERSPECTIVE));
	}

	ImGui::SetNextWindowPos(ImVec2(float(x + 10), float(y + 10)));
	ImGui::SetNextWindowBgAlpha(.85f);
	if (ImGui::Begin("Viewport transform", nullptr, ImGuiWindowFlags_NoDecoration |
		ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) {
		if (ImGui::RadioButton("Move [W]", operation == ImGuizmo::TRANSLATE)) setGizmoOperation(KEY_W);
		ImGui::SameLine();
		if (ImGui::RadioButton("Yaw [E]", operation == ImGuizmo::ROTATE_Z)) setGizmoOperation(KEY_E);
		ImGui::BeginDisabled(bool(dragAction));
		ImGui::Checkbox("Local", &local); ImGui::SameLine(); ImGui::Checkbox("Snap", &snap);
		ImGui::EndDisabled();
	}
	ImGui::End();
}

int EditorInterface::runGizmoSmoke(bool rotate)
{
	EditorObjectMgr* mgr = EditorObjectMgr::instance();
	if (!mgr || !land) return 0;
	EditorObject* selected = nullptr;
	for (EditorObject* obj : mgr->getBuildings()) {
		if (obj && obj->appearance() && obj->getForestID() == -1 && obj->getSpecialType() != EditorObjectMgr::NAV_MARKER) {
			selected = obj; break;
		}
	}
	if (!selected) return 0;
	Select();
	mgr->unselectAll(); mgr->select(*selected, true);
	const glm::vec3 start = selected->getPosition();
	const int before = undoMgr.GetCurrentPosition();
	beginGizmoDrag();
	for (int i = 1; i <= 3; ++i)
		updateGizmoDrag(glm::translate(glm::mat4(1.f), glm::vec3(64.f, -32.f, 0.f) * (float(i) / 3.f)));
	endGizmoDrag();
	const glm::vec3 moved = selected->getPosition();
	const bool delta = fabsf(moved.x - start.x - 64.f) < .01f && fabsf(moved.y - start.y + 32.f) < .01f;
	const bool one = undoMgr.GetCurrentPosition() == before + 1;
	const bool undo = one && undoMgr.HaveUndo() && undoMgr.Undo() && glm::length(selected->getPosition() - start) < .01f;
	if (mc2_diag::tagRequested("GIZMO"))
		fprintf(stderr, "[GIZMO] delta=%d one_action=%d undo=%d expected=64,-32 actual=%.3f,%.3f\n",
			delta, one, undo, moved.x - start.x, moved.y - start.y);
	operation = rotate ? ImGuizmo::ROTATE_Z : ImGuizmo::TRANSLATE;
	frameSelectedObjects();
	return delta && one && undo;
}
