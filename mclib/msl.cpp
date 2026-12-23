#include "Gates/preferences_legacy.h"
//-------------------------------------------------------------------------------
//
// Multiple TG Shape Layer
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
// Replace MLR for a myriad number of reasons.
//
// Started 4/16/99
//
// FFS
//
//-------------------------------------------------------------------------------

//-------------------------------------------------------------------------------
// Include Files

#include "msl_internal.h"
#include "drawn_box.h"
#include "msl_text.h"


// FRAME-JOBS-2D: counts ResubmitCachedGpuLightData calls made from worker threads.
// Must remain 0 every frame — nonzero means the split boundary is broken.
std::atomic<int> g_workerResubmitCalls{0};

//-------------------------------------------------------------------------------
void GetNextLine (char *rawData, char *result)
{
	mc2::msl::nextLineAfterFirstNewline(rawData, result);
}
	
//-------------------------------------------------------------------------------
bool useSlerping = false;

//-------------------------------------------------------------------------------
// TG_TypeMultiShape
void TG_TypeMultiShape::growDrawnBox (mc2::DrawnBox& box, const TG_AnimateShape* anim, mc2::czstring joint, mc2::czstring joint2) const
{
	std::vector<mc2::DrawnNode> nodes(static_cast<size_t>(numTG_TypeShapes));
	std::vector<const TG_Animation*> tracks(nodes.size(), nullptr);
	long frames = 1;
	const auto named = [](mc2::czstring wanted, mc2::czstring id) { return wanted && S_stricmp(wanted, "NONE") != 0 && S_stricmp(wanted, id) == 0; };
	for (size_t n = 0; n < nodes.size(); ++n) {
		TG_TypeNode* type = listOfTypeShapes[n];
		mc2::DrawnNode& node = nodes[n];
		for (size_t p = 0; p < nodes.size() && node.parent < 0; ++p)
			if (p != n && strcmp(type->getParentId(), listOfTypeShapes[p]->getNodeId()) == 0) node.parent = static_cast<int>(p);
		node.offset = node.parent < 0 ? type->GetNodeCenter() : type->GetRelativeNodeCenter();
		node.turns = named(joint, type->getNodeId()) || named(joint2, type->getNodeId());
		for (long t = 0; anim && t < anim->count; ++t) {
			const TG_Animation& track = anim->listOfAnimation[t];
			if (!track.quat || !track.numFrames || S_stricmp(track.nodeId, type->getNodeId()) != 0) continue;
			tracks[n] = &track;
			frames = std::max(frames, static_cast<long>(track.numFrames));
		}
		if (type->GetNodeType() != SHAPE_NODE || S_strnicmp(type->getNodeId(), "SpotLight_", 10) == 0 || !type->GetNumTypeVertices()) continue;
		const TG_TypeVertex* v = static_cast<const TG_TypeShape*>(type)->GetTypeVertices();
		node.mn = node.mx = v[0].position;
		for (int i = 1; i < type->GetNumTypeVertices(); ++i) {
			node.mn = glm::min(node.mn, v[i].position);
			node.mx = glm::max(node.mx, v[i].position);
		}
	}
	mc2::sim::PoseNodeInput pose;
	for (long f = 0; f < frames; ++f)
		mc2::growDrawnBox(box, nodes, [&](int n) -> const mc2::sim::PoseNodeInput* {
			const TG_Animation* t = tracks[n];
			if (!t) return nullptr;
			const long at = std::min(f, static_cast<long>(t->numFrames) - 1);
			pose.animation = t->quat[at];
			pose.translation = t->pos ? t->pos[at] : nodes[n].offset;
			return &pose;
		});
}

//-------------------------------------------------------------------------------
// TG_MultiShape & TG_TypeMultiShape
//This function copies the entire multi-shape to the new pointer.
//It does malloc and the newShape is a completely independant copy
//That must be destroyed or memory will leak!
TG_MultiShapePtr TG_TypeMultiShape::CreateFrom (void)
{
	auto newShape = std::make_unique<TG_MultiShape>();
	gosASSERT(newShape != nullptr);
	
#ifdef _DEBUG
	if (numTG_TypeShapes == 0)
		STOP(("Tried to create a shape with no data Named %s",shapeName));
#endif

	//listOfShapes
	newShape->numTG_Shapes = numTG_TypeShapes;
	std::vector<TG_ShapeRec>(numTG_TypeShapes).swap(newShape->shapeRecStore);
	newShape->listOfShapes = newShape->shapeRecStore.data();

	for (long i=0;i<numTG_TypeShapes;i++)
	{
		newShape->listOfShapes[i].node = listOfTypeShapes[i]->CreateFrom();
	}

	//Setup Heirarchy again because pointers are not valid!
	for (int i=0;i<numTG_TypeShapes;i++)
	{
		newShape->listOfShapes[i].parentNode = nullptr;
		newShape->listOfShapes[i].currentAnimation = nullptr;
		newShape->listOfShapes[i].shapeToWorld = glm::mat4(1.0f);
		newShape->listOfShapes[i].worldToShape = glm::mat4(1.0f);
		newShape->listOfShapes[i].calcedThisFrame = -1;
		newShape->listOfShapes[i].processMe = true;
		newShape->listOfShapes[i].baseRotation.w = 1.0f;
		newShape->listOfShapes[i].baseRotation.x = 
		newShape->listOfShapes[i].baseRotation.y = 
		newShape->listOfShapes[i].baseRotation.z = 0.0f;

		//----------------------------------------------------------------------------------
		// For each shape, look for another node whose NodeId matches this shape's parentId
		for (long j=0;j<numTG_TypeShapes;j++)
		{
			if (strcmp(newShape->listOfShapes[i].node->myType->getParentId(),newShape->listOfShapes[j].node->myType->getNodeId()) == 0)
			{
				//-------------------------------
				// Found it!
				newShape->listOfShapes[i].parentNode = &(newShape->listOfShapes[j]);
				break;
			}
		}

		//----------------------------------------------------------------------------
		// Do NOT need to reset nodeCenters as they are correct for each node copied!
	}

	newShape->frameNum = 0.0f;

	newShape->myMultiType = this;
	
	newShape->isHudElement = false;
	
	return newShape.release(); // factory transfers ownership to the caller
}	
