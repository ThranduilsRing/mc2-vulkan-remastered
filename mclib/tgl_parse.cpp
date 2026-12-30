// TG shapes: ASE file parsing and shape loading (TG_TypeShape::ParseASEFile), textures, imported meshes, camera/fog/light setup.
// Declared in the class headers; shared names in tgl_internal.h.
#include "mc2_czstring.h"
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include "texture_assets.h"
#include "tgl_internal.h"
#include "mc2fmt.h"
#include "ase_scan.h"
#include "sim_overlap.h"
#include "../code/tick_commit.h"


//-------------------------------------------------------------------------------
//Function return 0 is OK.  -1 if file is not ASE Format or missing data.
//This function simply parses the ASE buffers handed to it.  This allows
//users to load the ase file themselves and manage their own memory for it.
//It allocates memory for internal Lists (vector stores owned by the shape).
//
// NOTE: Only takes the first GEOMOBJECT from the ASE file.  Multi-object
// Files will require user intervention to parse!!
long TG_TypeShape::ParseASEFile (BYTE *aseBuffer, mc2::czstring fileName)
{
	const auto refuse = [&](mc2::czstring missing)
	{
		MC2_LOG(Io, Error, "[ASE_NODE_BAD] file={} node={} has no {}; not loaded", fileName, nodeId, missing);
		init();
		return -1L;
	};
	const auto readNumber = [](char *&cursor, char *result, size_t resultSize)
	{
		char *next = GetNumberData(cursor, result, resultSize);
		if (!next)
			return false;
		cursor = next;
		return true;
	};
	char *nodeName = strstr(reinterpret_cast<char *>(aseBuffer),ASE_NODE_NAME);
	if (!nodeName)
		return refuse(ASE_NODE_NAME);

	char nodeString[1024];
	nodeName += strlen(ASE_NODE_NAME);
	if (*nodeName)
		nodeName++;
	GetNameData(nodeName,nodeString);

#ifdef _DEBUG
	if (strlen(nodeString) >= TG_NODE_ID)
	{
		if (!silentMode)
			PAUSE(("WARNING: Node name \"%s\" exceeds the %d byte limit in Shape %s!", nodeString, TG_NODE_ID - 1, fileName));
	}
#endif

	const size_t idCapacity = sizeof(nodeId);
	strncpy(nodeId, nodeString, idCapacity - 1);
	nodeId[idCapacity - 1] = '\0';
	
	char* parentName = strstr(nodeName,ASE_NODE_PARENT);

	//-------------------------------------------------------------------
	// Must also check to make sure we HAVE a parent.
	// We will get the next GeomObject's parent if we don't check length!
	if ((parentName != nullptr) && ((parentName - nodeName) < MAX_SCAN_LENGTH))
	{
		parentName += strlen(ASE_NODE_PARENT);
		if (*parentName)
			parentName++;
		GetNameData(parentName,nodeString);
		
		strncpy(parentId, nodeString, idCapacity - 1);
		parentId[TG_NODE_ID - 1] = '\0';
	}
	else
	{
		strcpy(parentId,"None");
	}

	nodeName = strstr(reinterpret_cast<char *>(aseBuffer),ASE_NODE_POS);
	if (!nodeName)
		return refuse(ASE_NODE_POS);

	nodeName += strlen(ASE_NODE_POS);
	if (*nodeName)
		nodeName++;

	char numData[512];
	float center[3];
	for (float & value : center)
	{
		if (!readNumber(nodeName, numData, sizeof(numData)))
			return refuse(ASE_NODE_POS);
		value = static_cast<float>(atof(numData));
	}
	nodeCenter.x = -center[0];
	nodeCenter.z = center[1];
	nodeCenter.y = center[2];

	char *vertexCount = strstr(reinterpret_cast<char *>(aseBuffer),ASE_NUM_VERTEX);
	if (!vertexCount)
		return refuse(ASE_NUM_VERTEX);

	numTypeVertices = atol(vertexCount + strlen(ASE_NUM_VERTEX));
	if (numTypeVertices == 0)			//NO Data for this node.  WARN and then do NOT allocate anything!
	{
#ifdef _DEBUG
		if (!silentMode)
			PAUSE(("WARNING: No Vertices for Shape Node %s in Shape %s!",nodeId,fileName));
#endif
		init();

		return (0);
	}

	char *faceCount = strstr(reinterpret_cast<char *>(aseBuffer),ASE_NUM_FACE);
	if (!faceCount)
		return refuse(ASE_NUM_FACE);

	numTypeTriangles = atol(faceCount + strlen(ASE_NUM_FACE));
	gosASSERT(numTypeTriangles != 0);

	if (numTypeVertices > kMaxShapeVertices || numTypeTriangles > kMaxShapeTriangles)
	{
		MC2_LOG(Io, Error, "[SHAPE_COUNT_BAD] file={} vertices={} triangles={} (over {} / {}; node skipped)", fileName, numTypeVertices, numTypeTriangles, kMaxShapeVertices, kMaxShapeTriangles);
		init();
		return (-1);
	}

	const auto validVertexIndex = [&](long index) -> long
	{
		return (index >= 0 && index < static_cast<long>(numTypeVertices)) ? index : 0;
	};

	typeVertexStore.resize(numTypeVertices);
	listOfTypeVertices = typeVertexStore.data();

	memset(listOfTypeVertices,0xff,sizeof(TG_TypeVertex) * numTypeVertices);

	std::vector<int> vertexNormalCount(numTypeVertices, 0);
	mc2_ase::FirstRecord vertices(reinterpret_cast<char*>(aseBuffer), ASE_MESH_VERTEX_ID, mc2_ase::IdFormat::vertex);
	mc2_ase::FirstRecord faces(reinterpret_cast<char*>(aseBuffer), ASE_MESH_FACE_ID, mc2_ase::IdFormat::face);
	mc2_ase::FirstRecord normals(reinterpret_cast<char*>(aseBuffer), ASE_FACE_NORMAL_ID, mc2_ase::IdFormat::normal);
	// This parser only reads aseBuffer. Same needles and haystack start as
	// the per-face lookups below; keep their assertions at the original sites.
	char* textureVertices = strstr(reinterpret_cast<char*>(aseBuffer), ASE_NUM_TVERTEX);
	char* colourVertices = strstr(reinterpret_cast<char*>(aseBuffer), ASE_NUM_CVERTEX);

	for (int i=0;i<numTypeVertices;i++)
	{
		char numberData[256];

		char vertexID[256];
		mc2::fmt::to_buf(vertexID, "{}{: 5d}", mc2::fmt::safe(ASE_MESH_VERTEX_ID), mc2::fmt::as_i32(i));

		char *vertexData = vertices.find(i);
		if (!vertexData)
			return refuse(ASE_MESH_VERTEX_ID);
			
		vertexData += strlen(vertexID);
		if (*vertexData)
			vertexData++;

		if (!readNumber(vertexData, numberData, sizeof(numberData)))
			return refuse(ASE_MESH_VERTEX_ID);
		listOfTypeVertices[i].position.x = -static_cast<float>(atof(numberData));

		if (!readNumber(vertexData, numberData, sizeof(numberData)))
			return refuse(ASE_MESH_VERTEX_ID);
		listOfTypeVertices[i].position.z = static_cast<float>(atof(numberData));

		if (!readNumber(vertexData, numberData, sizeof(numberData)))
			return refuse(ASE_MESH_VERTEX_ID);
		listOfTypeVertices[i].position.y = static_cast<float>(atof(numberData));

		//------------------------------------------------
		// Next, Vertex Normal
		// These are "funny" because MAX writes out a
		// separate normal for each instance of the vertex
		// wrt a face.  So we must catch EVERY instance
		// and average together and then normalize.
		// As such, we must now extract during the Face part below
		// Just init the normal here!
		listOfTypeVertices[i].normal.x = 
		listOfTypeVertices[i].normal.y = 
		listOfTypeVertices[i].normal.z = 0.0f;


		listOfTypeVertices[i].aRGBLight 			= 0xff000000;

	}

	typeTriangleStore.resize(numTypeTriangles);
	listOfTypeTriangles = typeTriangleStore.data();

	memset(listOfTypeTriangles,0xff,sizeof(TG_TypeTriangle) * numTypeTriangles);

	for (int i=0;i<numTypeTriangles;i++)
	{
		char numberData[256];

		char faceId[256];
		mc2::fmt::to_buf(faceId, "{}{: 5d}:", mc2::fmt::safe(ASE_MESH_FACE_ID), mc2::fmt::as_i32(i));

		char *faceData = faces.find(i);
		if (!faceData)
			return refuse(ASE_MESH_FACE_ID);

		faceData = strstr(faceData,"A:");
		if (!faceData || !readNumber(faceData, numberData, sizeof(numberData)))
			return refuse(ASE_MESH_FACE_ID);
		listOfTypeTriangles[i].Vertices[0] = static_cast<DWORD>(validVertexIndex(atol(numberData)));

		faceData = strstr(faceData,"B:");
		if (!faceData || !readNumber(faceData, numberData, sizeof(numberData)))
			return refuse(ASE_MESH_FACE_ID);
		listOfTypeTriangles[i].Vertices[1] = static_cast<DWORD>(validVertexIndex(atol(numberData)));

		faceData = strstr(faceData,"C:");
		if (!faceData || !readNumber(faceData, numberData, sizeof(numberData)))
			return refuse(ASE_MESH_FACE_ID);
		listOfTypeTriangles[i].Vertices[2] = static_cast<DWORD>(validVertexIndex(atol(numberData)));

		if ((numTextures/2) <= 1)		//We don't need the MATLID, its always 0.  Now divBytwo to load shadow texture as well.
			listOfTypeTriangles[i].localTextureHandle = 0;
		else
		{
			//Must parse MATLID to find material ID.
			faceData = strstr(faceData,ASE_FACE_MATERIAL_ID);
			if (!faceData)
				return refuse(ASE_FACE_MATERIAL_ID);

			faceData += strlen(ASE_FACE_MATERIAL_ID);
			if (*faceData)
				faceData++;

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_FACE_MATERIAL_ID);

			int matLid = atol(numberData);
			if (matLid < 0)
				matLid = 0;
			if (matLid >= (numTextures/2))
				matLid = (numTextures/2) - 1;

			listOfTypeTriangles[i].localTextureHandle = matLid;

		}

		listOfTypeTriangles[i].renderStateFlags = 0;		//No Flags yet.

		//
		mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_TVFACES));

		faceData = strstr(reinterpret_cast<char *>(aseBuffer),faceId);
		if (faceData && textureVertices)
		{
			faceData += strlen(faceId);
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_NUM_TVFACES);
			if (atol(numberData) == 0)
				textureVertices = nullptr;
		}
		if (faceData && textureVertices)
		{
	
			glm::vec3 tVFaces;
	
			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_TFACE_ID), mc2::fmt::as_i32(i));
	
			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_TFACE_ID);
	
			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TFACE_ID);
			tVFaces.x = static_cast<float>(atol(numberData));
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TFACE_ID);
			tVFaces.y = static_cast<float>(atol(numberData));
	
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TFACE_ID);
			tVFaces.z = static_cast<float>(atol(numberData));
	
			mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_TVERTEX));
	
			faceData = textureVertices;
			gosASSERT(faceData != nullptr);
	
			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_TVERT_ID), mc2::fmt::as_i32(static_cast<int>(tVFaces.x)));
	
			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_TVERT_ID);
	
			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TVERT_ID);
			listOfTypeTriangles[i].uvdata.u0 = static_cast<float>(atof(numberData));
	
			if ((listOfTypeTriangles[i].uvdata.u0 > 100.0f) || (listOfTypeTriangles[i].uvdata.u0 < -100.0f))
			{
#ifdef _DEBUG
				if (!silentMode)
					PAUSE(("WARNING: U0 is %f which is out of range in Shape %s!",listOfTypeTriangles[i].uvdata.u0,fileName));
#endif
				listOfTypeTriangles[i].uvdata.u0 = 0.0f;
			}
	
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TVERT_ID);
			listOfTypeTriangles[i].uvdata.v0 = 1.0f - static_cast<float>(atof(numberData));
	
			if ((listOfTypeTriangles[i].uvdata.v0 > 100.0f) || (listOfTypeTriangles[i].uvdata.v0 < -100.0f))
			{
#ifdef _DEBUG
				if (!silentMode)
					PAUSE(("WARNING: V0 is %f which is out of range in Shape %s!",listOfTypeTriangles[i].uvdata.v0,fileName));
#endif
				listOfTypeTriangles[i].uvdata.v0 = 0.0f;
			}
	
			mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_TVERTEX));
	
			faceData = textureVertices;
			gosASSERT(faceData != nullptr);
	
			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_TVERT_ID), mc2::fmt::as_i32(static_cast<int>(tVFaces.y)));
	
			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_TVERT_ID);
	
			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TVERT_ID);
			listOfTypeTriangles[i].uvdata.u1 = static_cast<float>(atof(numberData));
			if ((listOfTypeTriangles[i].uvdata.u1 > 100.0f) || (listOfTypeTriangles[i].uvdata.u1 < -100.0f))
			{
#ifdef _DEBUG
				if (!silentMode)
					PAUSE(("WARNING: U1 is %f which is out of range in Shape %s!",listOfTypeTriangles[i].uvdata.u1,fileName));
#endif
				listOfTypeTriangles[i].uvdata.u1 = 0.0f;
			}
	
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TVERT_ID);
			listOfTypeTriangles[i].uvdata.v1 = 1.0f - static_cast<float>(atof(numberData));
			if ((listOfTypeTriangles[i].uvdata.v1 > 100.0f) || (listOfTypeTriangles[i].uvdata.v1 < -100.0f))
			{
#ifdef _DEBUG
				if (!silentMode)
					PAUSE(("WARNING: V1 is %f which is out of range in Shape %s!",listOfTypeTriangles[i].uvdata.v1,fileName));
#endif
				listOfTypeTriangles[i].uvdata.v1 = 0.0f;
			}
	
			mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_TVERTEX));
	
			faceData = textureVertices;
			gosASSERT(faceData != nullptr);
	
			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_TVERT_ID), mc2::fmt::as_i32(static_cast<int>(tVFaces.z)));
	
			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_TVERT_ID);
	
			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TVERT_ID);
			listOfTypeTriangles[i].uvdata.u2 = static_cast<float>(atof(numberData));
			if ((listOfTypeTriangles[i].uvdata.u2 > 100.0f) || (listOfTypeTriangles[i].uvdata.u2 < -100.0f))
			{
#ifdef _DEBUG
				if (!silentMode)
					PAUSE(("WARNING: U2 is %f which is out of range in Shape %s!",listOfTypeTriangles[i].uvdata.u2,fileName));
#endif
				listOfTypeTriangles[i].uvdata.u2 = 0.0f;
			}
	
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_TVERT_ID);
			listOfTypeTriangles[i].uvdata.v2 = 1.0f - static_cast<float>(atof(numberData));
			if ((listOfTypeTriangles[i].uvdata.v2 > 100.0f) || (listOfTypeTriangles[i].uvdata.v2 < -100.0f))
			{
#ifdef _DEBUG
				if (!silentMode)
					PAUSE(("WARNING: V2 is %f which is out of range in Shape %s!",listOfTypeTriangles[i].uvdata.v2,fileName));
#endif
				listOfTypeTriangles[i].uvdata.v2 = 0.0f;
			}
		}
		else
		{
			listOfTypeTriangles[i].uvdata.u0 = 
			listOfTypeTriangles[i].uvdata.v0 = 
   			listOfTypeTriangles[i].uvdata.u1 = 
   			listOfTypeTriangles[i].uvdata.v1 = 
   			listOfTypeTriangles[i].uvdata.u2 = 
   			listOfTypeTriangles[i].uvdata.v2 = 0.0f;
		}


		mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_CVFACES));

		faceData = strstr(reinterpret_cast<char *>(aseBuffer),faceId);
		if (faceData && colourVertices)
		{
			faceData += strlen(faceId);
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_NUM_CVFACES);
			if (atol(numberData) == 0)
				colourVertices = nullptr;
		}
		if (faceData && colourVertices)
		{

			glm::vec3 cVFaces;

			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_CFACE_ID), mc2::fmt::as_i32(i));

			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_CFACE_ID);

			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_CFACE_ID);
			cVFaces.x = static_cast<float>(atol(numberData));
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_CFACE_ID);
			cVFaces.y = static_cast<float>(atol(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_CFACE_ID);
			cVFaces.z = static_cast<float>(atol(numberData));

			mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_CVERTEX));

			faceData = colourVertices;
			gosASSERT(faceData != nullptr);

			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_VERTCOL_ID), mc2::fmt::as_i32(static_cast<int>(cVFaces.x)));

			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_VERTCOL_ID);

			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			float red = static_cast<float>(atof(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			float green = static_cast<float>(atof(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			float blue = static_cast<float>(atof(numberData));

			DWORD redC = red * 0xff;
			DWORD greenC = green * 0xff;
			DWORD blueC = blue * 0xff;

			listOfTypeVertices[listOfTypeTriangles[i].Vertices[0]].aRGBLight = (0xff << 24) + (redC << 16) + (greenC << 8) + blueC;

			mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_CVERTEX));

			faceData = colourVertices;
			gosASSERT(faceData != nullptr);

			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_VERTCOL_ID), mc2::fmt::as_i32(static_cast<int>(cVFaces.y)));

			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_VERTCOL_ID);

			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			red = static_cast<float>(atof(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			green = static_cast<float>(atof(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			blue = static_cast<float>(atof(numberData));

			redC = red * 0xff;
			greenC = green * 0xff;
			blueC = blue * 0xff;

			listOfTypeVertices[listOfTypeTriangles[i].Vertices[1]].aRGBLight = (0xff << 24) + (redC << 16) + (greenC << 8) + blueC;

			mc2::fmt::to_buf(faceId, "{}", mc2::fmt::safe(ASE_NUM_CVERTEX));

			faceData = colourVertices;
			gosASSERT(faceData != nullptr);

			mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_MESH_VERTCOL_ID), mc2::fmt::as_i32(static_cast<int>(cVFaces.z)));

			faceData = strstr(faceData,faceId);
			if (!faceData)
				return refuse(ASE_MESH_VERTCOL_ID);

			faceData += strlen(faceId);
				
			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			red = static_cast<float>(atof(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			green = static_cast<float>(atof(numberData));

			if (!readNumber(faceData, numberData, sizeof(numberData)))
				return refuse(ASE_MESH_VERTCOL_ID);
			blue = static_cast<float>(atof(numberData));

			redC = red * 0xff;
			greenC = green * 0xff;
			blueC = blue * 0xff;

			listOfTypeVertices[listOfTypeTriangles[i].Vertices[2]].aRGBLight = (0xff << 24) + (redC << 16) + (greenC << 8) + blueC;
		}
		else
		{
			listOfTypeVertices[listOfTypeTriangles[i].Vertices[0]].aRGBLight = 
			listOfTypeVertices[listOfTypeTriangles[i].Vertices[1]].aRGBLight = 
			listOfTypeVertices[listOfTypeTriangles[i].Vertices[2]].aRGBLight = 0xff000000;
		}


		mc2::fmt::to_buf(faceId, "{} {:d}", mc2::fmt::safe(ASE_FACE_NORMAL_ID), mc2::fmt::as_i32(i));
		faceData = normals.find(i);
		if (!faceData)
			return refuse(ASE_FACE_NORMAL_ID);

		faceData += strlen(faceId);
			
		if (!readNumber(faceData, numberData, sizeof(numberData)))
			return refuse(ASE_FACE_NORMAL_ID);
		listOfTypeTriangles[i].faceNormal.x = -static_cast<float>(atof(numberData));
			
		if (!readNumber(faceData, numberData, sizeof(numberData)))
			return refuse(ASE_FACE_NORMAL_ID);
		listOfTypeTriangles[i].faceNormal.z = static_cast<float>(atof(numberData));

		if (!readNumber(faceData, numberData, sizeof(numberData)))
			return refuse(ASE_FACE_NORMAL_ID);
		listOfTypeTriangles[i].faceNormal.y = static_cast<float>(atof(numberData));

		char vertexID[256];
		mc2::fmt::to_buf(vertexID, "{}", mc2::fmt::safe(ASE_VERTEX_NORMAL_ID));
		char *vertexData = faceData;
		for (int n = 0; n < 3; n++)
		{
			vertexData = strstr(vertexData,vertexID);
			if (!vertexData || !strpbrk(vertexData,"+-.0123456789"))
				break;
			if (!readNumber(vertexData, numberData, sizeof(numberData)))
				break;
			int vertexNum = static_cast<int>(validVertexIndex(atol(numberData)));
			vertexNormalCount[vertexNum]++;

			if (!strpbrk(vertexData,"+-.0123456789"))
				break;
			if (!readNumber(vertexData, numberData, sizeof(numberData)))
				break;
			listOfTypeVertices[vertexNum].normal.x += -static_cast<float>(atof(numberData));

			if (!strpbrk(vertexData,"+-.0123456789"))
				break;
			if (!readNumber(vertexData, numberData, sizeof(numberData)))
				break;
			listOfTypeVertices[vertexNum].normal.z += static_cast<float>(atof(numberData));

			if (!strpbrk(vertexData,"+-.0123456789"))
				break;
			if (!readNumber(vertexData, numberData, sizeof(numberData)))
				break;
			listOfTypeVertices[vertexNum].normal.y += static_cast<float>(atof(numberData));
		}

	}

	//-----------------------------------------------
	// Must average together the vertexNormals
	for (int i=0;i<numTypeVertices;i++)
	{
		if (vertexNormalCount[i] == 0)
		{
			listOfTypeVertices[i].normal.x = 0.0f;
			listOfTypeVertices[i].normal.y = 0.0f;
			listOfTypeVertices[i].normal.z = 0.0f;
		}
		else
		{
			listOfTypeVertices[i].normal.x /= static_cast<float>(vertexNormalCount[i]);
			listOfTypeVertices[i].normal.y /= static_cast<float>(vertexNormalCount[i]);
			listOfTypeVertices[i].normal.z /= static_cast<float>(vertexNormalCount[i]);

			if (glm::length(listOfTypeVertices[i].normal) > Stuff::SMALL)
				listOfTypeVertices[i].normal = glm::normalize(listOfTypeVertices[i].normal);
		}
	}

	return(0);
}	

//-------------------------------------------------------------------------------
//Need this so that Multi-Shapes can let each shape know texture info.
void TG_TypeShape::CreateListOfTextures (TG_TexturePtr list, DWORD numTxms)
{
	numTextures = numTxms;
	if (numTextures)
	{
		tinyTextureStore.resize(numTextures);
		listOfTextures = tinyTextureStore.data();

	   for (long i=0;i<numTextures;i++)
	   {
		   //-------------------------------------------------------------------------------
		   // Get and store texture Name.  Will need multiple for Multi-Sub if implemented
		   // NEVER GET ACTUAL TEXTURES HERE.  ALWAYS HAPPENS IN MULTI!!!!!!!!!!
		   // Just set 'em!
		   listOfTextures[i].mcTextureNodeIndex = list[i].mcTextureNodeIndex;
		   listOfTextures[i].gosTextureHandle = list[i].gosTextureHandle; 
		   listOfTextures[i].textureAlpha = list[i].textureAlpha;
	   }
 	}
	else
		listOfTextures = nullptr;
}	

//-------------------------------------------------------------------------------
//Function returns 0 if OK.  -1 if textureNum is out of range of numTextures.
//This function takes the gosTextureHandle passed in and assigns it to the
//textureNum entry of the listOfTextures;
long TG_TypeShape::SetTextureHandle (DWORD textureNum, DWORD gosTextureHandle)
{
	if (textureNum >= numTextures)
		return(-1);

	listOfTextures[textureNum].mcTextureNodeIndex = gosTextureHandle;
	if (mc2::tick::collecting() || mc2::overlap::onSimWorker()) {
		// The draw reads this type slot while the worker ticks, and sourceId() returns 0 there: keep the node only and
		// resolve the gos handle on Main at the commit (after commitTickTextures created the pending sources).
		const DWORD node = gosTextureHandle;
		if (mc2::tick::defer(mc2::tick::Queue::MoverUi, [this, textureNum, node] {
				if (textureNum < numTextures && listOfTextures[textureNum].mcTextureNodeIndex == node)
					listOfTextures[textureNum].gosTextureHandle = mc2::textures::sourceId(node);
			}))
			return(0);
	}
	listOfTextures[textureNum].gosTextureHandle = mc2::textures::sourceId(gosTextureHandle);

	return(0);
}

//-------------------------------------------------------------------------------
//Function returns 0 if OK.  -1 if textureNum is out of range of numTextures.
//This function takes the gosTextureHandle passed in and assigns it to the
//textureNum entry of the listOfTextures;
long TG_TypeShape::SetTextureAlpha (DWORD textureNum, bool alphaFlag)
{
	if (textureNum >= numTextures)
		return(-1);

	listOfTextures[textureNum].textureAlpha = alphaFlag;

	return(0);
}

//-------------------------------------------------------------------------------
// Track D — populate this shape from a format-agnostic importer (FBX/GLB).
// The caller moves in its vertex and triangle vectors; the shape owns them and copies node identity. The shape's
// init() defaults (alphaTestOn=false, filterOn=true, hot* sentinels) remain
// in place; callers that need different values use the existing setters.
void TG_TypeShape::InitFromImportedMesh(mc2::czstring nodeIdIn, mc2::czstring parentIdIn,
                                        const glm::vec3& center,
                                        std::vector<TG_TypeVertex>&& vertices,
                                        std::vector<TG_TypeTriangle>&& triangles)
{
	// Node identity. VALIDATE-SCENE-ASSIMP-NAME-LEN-1: GLB node names may exceed
	// the fixed TG_NODE_ID field; strncpy truncates safely. Log original->truncated
	// so the mapping is visible (matters for M2 animation binding; static import
	// does not bind by name). Stock ASE names already fit, so this never fires for them.
	if (nodeIdIn && strlen(nodeIdIn) >= TG_NODE_ID) {
		char trunc[TG_NODE_ID];
		strncpy(trunc, nodeIdIn, TG_NODE_ID - 1);
		trunc[TG_NODE_ID - 1] = '\0';
		mc2::fmt::print_out("[MECH_SKEL] nodeId truncated: '{}' -> '{}'\n", mc2::fmt::safe(nodeIdIn), mc2::fmt::safe(trunc));
		fflush(stdout);
	}
	InitContentNode(nodeIdIn ? nodeIdIn : "", parentIdIn ? parentIdIn : "None", center, center);

	// Take ownership of the caller's geometry; the lists stay views of the stores.
	importedMesh       = true;
	typeVertexStore    = std::move(vertices);
	typeTriangleStore  = std::move(triangles);
	numTypeVertices    = static_cast<DWORD>(typeVertexStore.size());
	numTypeTriangles   = static_cast<DWORD>(typeTriangleStore.size());
	listOfTypeVertices  = typeVertexStore.data();
	listOfTypeTriangles = typeTriangleStore.data();

}
