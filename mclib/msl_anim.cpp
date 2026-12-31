#include "math/sim_math.h"
// Multi shape layer: TG_AnimateShape and _TG_Animation: binary load / save, ASE animation import and animation state.
// Declared in the class headers; shared names in msl_internal.h.
#include "mc2_czstring.h"
#include "msl_internal.h"
#include "mc2fmt.h"
#include "vfs.h"
#include "../GameOS/gameos/utils/mc2log.h"


//-------------------------------------------------------------------------------
// class TG_AnimateShape
//-------------------------------------------------------------------------------
void _TG_Animation::SaveBinaryCopy (File *binFile)
{
	if (S_stricmp(nodeId, "NONE"))
	{
		char buf[TG_NODE_ID] = {};
		strncpy(buf, nodeId, sizeof(buf));
		binFile->write(reinterpret_cast<MemoryPtr>(buf),TG_NODE_ID);
		binFile->writeInt(-1);
		File &animWriter = *binFile;
		animWriter.writeInt(numFrames);
		binFile->writeFloat(frameRate);
		binFile->writeFloat(tickRate);
		
		if (quat)
			binFile->writeInt(sizeof(glm::quat) * numFrames);
		else
			binFile->writeInt(0);
			
		if (pos)
			binFile->writeInt(sizeof(glm::vec3) * numFrames);
		else
			binFile->writeInt(0);
		
		if (quat)
			binFile->write(reinterpret_cast<MemoryPtr>(quat),sizeof(glm::quat) * numFrames);
			
		if (pos)
			binFile->write(reinterpret_cast<MemoryPtr>(pos),sizeof(glm::vec3) * numFrames);
	}
}

//-------------------------------------------------------------------------------
bool _TG_Animation::LoadBinaryCopy (File *binFile)
{
	if (binFile->read(reinterpret_cast<MemoryPtr>(nodeId), TG_NODE_ID) != TG_NODE_ID) return false;
	nodeId[TG_NODE_ID - 1] = '\0';		// file content: a full 25-byte id has no NUL
	const auto start = binFile->getLogicalPosition();
	File &animReader = *binFile;
	shapeId = animReader.readInt();
	numFrames = animReader.readInt();
	frameRate = binFile->readFloat();
	tickRate = binFile->readFloat();
	
	const auto quatRAM = binFile->readInt();
	const auto posRAM = binFile->readInt();
	if (binFile->getLogicalPosition() - start != 4 * sizeof(int) + 2 * sizeof(float)) return false;

	// Frame counts and track sizes are file content: a track must be exactly numFrames records, and no animation has this many frames.
	constexpr DWORD kMaxFrames = 100000;
	const bool sizesOK = numFrames <= kMaxFrames
		&& (quatRAM == 0 || static_cast<size_t>(quatRAM) == sizeof(glm::quat) * numFrames)
		&& (posRAM == 0 || static_cast<size_t>(posRAM) == sizeof(glm::vec3) * numFrames)
		&& quatRAM >= 0 && posRAM >= 0;
	if (!sizesOK)
	{
		MC2_LOG(Io, Error, "[ANIM_TRACK_BAD] node={} frames={} quatBytes={} posBytes={} (the sizes do not match the frame count; animation file rejected)",
			nodeId, numFrames, quatRAM, posRAM);
		numFrames = 0;
		quat = nullptr;
		pos = nullptr;
		return false;
	}

	if (quatRAM)
	{
		quatStore.resize(numFrames);
		quat = quatStore.data();
		if (binFile->read(reinterpret_cast<MemoryPtr>(quat), quatRAM) != quatRAM) return false;
	}
	else
		quat = nullptr;
		
	if (posRAM)
	{
		posStore.resize(numFrames);
		pos = posStore.data();
		if (binFile->read(reinterpret_cast<MemoryPtr>(pos), posRAM) != posRAM) return false;
	}
	else
		pos = nullptr;
	return true;
}

//-------------------------------------------------------------------------------
long TG_AnimateShape::LoadBinaryCopy (mc2::czstring fileName)
{
	destroy();
	File binFile;
	long result = binFile.open(fileName);
	if (result != NO_ERR)
		return -1;
		
	const auto animFileVersion = binFile.readInt();
	if (binFile.getLogicalPosition() != sizeof(int)) return -1;
	if (animFileVersion == CURRENT_ANIM_VERSION)
	{
		File &animLoader = binFile;
		count = animLoader.readInt();
		
		if (binFile.getLogicalPosition() != 2 * sizeof(int)) {
			destroy();
			return -1;
		}
		if (count)
		{
			if (count < 0 || count > 4096)
			{
				MC2_LOG(Io, Error, "[ANIM_TRACK_BAD] file={} animations={} (not a plausible animation count; rejected)", fileName, count);
				count = 0;
				return -1;
			}
			animationStore = std::vector<TG_Animation>(static_cast<size_t>(count));
			listOfAnimation = animationStore.data();
 			
			for (long i=0;i<count;i++)
			{
				if (!listOfAnimation[i].LoadBinaryCopy(&binFile))
				{
					destroy();
					return -1;
				}
			}
		}
		else
			listOfAnimation = nullptr;
	}
	else
	{
		return -1;
	}
	
	return 0;
}

//-------------------------------------------------------------------------------
void TG_AnimateShape::SaveBinaryCopy (mc2::czstring fileName)
{
	File binFile;
	binFile.create(fileName);
	
	File &animArchive = binFile;
	animArchive.writeInt(CURRENT_ANIM_VERSION);
	
	//ListOfAnimations
	int namedTracks = 0;	//A node without animation data has a track named NONE.
	for (long i=0;i<count;i++)
	{
			if (S_stricmp(listOfAnimation[i].nodeId, "NONE"))
			namedTracks++;
	}

	binFile.writeInt(namedTracks);

	//ListOfAnimations
	if (count)
	{
 		for (long i=0;i<count;i++)
			listOfAnimation[i].SaveBinaryCopy(&binFile);
	}
}

//-------------------------------------------------------------------------------
//This function frees all of the RAM allocated by this class and resets vars to initial state.
void TG_AnimateShape::destroy (void)
{
	bindingId_ = nextAnimationBindingId();
	std::vector<TG_Animation>().swap(animationStore);
	listOfAnimation = nullptr;
	count = 0;
}

FilePtr tglLogFile = static_cast<FilePtr>(nullptr);

//-------------------------------------------------------------------------------
//This function loads the animation data contained in the file passed in.
//It sets up a pointer to the multi-shape so that animation data for each
//Node in the Multi-Shape can be loaded.
//It mallocs memory.
long TG_AnimateShape::LoadTGMultiShapeAnimationFromASE (mc2::czstring fileName, TG_TypeMultiShapePtr shape, bool skipIfBinary, bool forceMakeBinary, bool saveBinary)
{
	bindingId_ = nextAnimationBindingId();
	//------------------------------------------------------
	// New!  Checks for Binary file to load instead.
	//
	// If Binary is older or equal to ASE, re-parses ASE and
	// saves binary.
	//
	// If Binary does not exist, does the above, too!
	// 
	// If Binary exists and is newer, just loads that.
	// MUCH FASTER!
	//
	bool makeBinary = false;

	char drive[MAX_PATH];
	char dir[MAX_PATH];
	char name[MAX_PATH];
	char ext[MAX_PATH];
	_splitpath(fileName,drive,dir,name,ext);

	FullPathFileName binaryFileName;
	binaryFileName.init(tglPath,name,".agl");

	if( !forceMakeBinary )
	{
		if (fileExists(binaryFileName) && !fileExists(fileName))
		{
			File binFile;
			
			long result = binFile.open(binaryFileName);
			if (result != NO_ERR)
			{
				makeBinary = true;
			}
			else
			{
				const auto versionId = binFile.readInt();
				if (versionId != CURRENT_ANIM_VERSION)
					makeBinary = true;
			}
		}
		else
		{
			makeBinary = true;
		}
	}
	else
	{
		makeBinary = true;
	}

	if (!makeBinary)
	{
		if (!skipIfBinary)
			return (LoadBinaryCopy(binaryFileName));
		else
			return 0;
	}
	else
	{
		//-----------------------------------------------------
		// Fully loads and parses an ASE File.  These files are
		// output by 3D Studio MAX's ASCII Scene Exporter.
		//
		shapeIdsSet = false;
	
        File aseFile;
        const long openResult = aseFile.open(fileName);
        if (openResult != NO_ERR) return openResult;
        const long aseFileSize = static_cast<long>(aseFile.fileSize());
        BYTE* aseContents = static_cast<BYTE*>(malloc(aseFileSize + 1));
        gosASSERT(aseContents != nullptr);
        const long dataRead = aseFile.read(aseContents, aseFileSize);
        aseFile.close();
        if (dataRead != aseFileSize) { free(aseContents); return READ_PAST_EOF_ERR; }
		aseContents[aseFileSize] = 0;
	
		//----------------------------------------
		// Check for valid ASE Header data.
		if (S_strnicmp(ASE_HEADER,reinterpret_cast<char *>(aseContents),strlen(ASE_HEADER)) != 0)
		{
			free(aseContents);
			return(-1);
		}

		//------------------------------------------
		// Frame range and rates from the header. A file without them is refused: same frame limit as the binary form.
		char firstText[512], lastText[512], speedText[512], ticksText[512];
		char *aseText = reinterpret_cast<char *>(aseContents);
		const bool complete = GetKeyNumber(aseText,ASE_ANIM_FIRST_FRAME,firstText) && GetKeyNumber(aseText,ASE_ANIM_LAST_FRAME,lastText)
			&& GetKeyNumber(aseText,ASE_ANIM_FRAME_SPEED,speedText) && GetKeyNumber(aseText,ASE_ANIM_TICKS_FRAME,ticksText);
		const long firstFrame = complete ? atol(firstText) : 0;
		const long lastFrame = complete ? atol(lastText) : 0;
		if (!complete || lastFrame < firstFrame || static_cast<long long>(lastFrame) - firstFrame >= 100000)
		{
			MC2_LOG(Io, Error, "[ASE_ANIM_BAD] file={} (no usable frame range or rate in the header; not loaded)", fileName);
			free(aseContents);
			return(-1);
		}
		const long numFrames = (lastFrame - firstFrame) + 1;
		float frameRate = static_cast<float>(atof(speedText));
		float tickRate = static_cast<float>(atof(ticksText));
	
		//----------------------------------------------------------------------------
		// For each TG_Shape in MultiShape passed in, find any and all animation Data
		count = shape->GetNumShapes();
		animationStore = std::vector<TG_Animation>(static_cast<size_t>(count));
		listOfAnimation = animationStore.data();
	
		//----------------------------------------------------------------------------
		// Scan the Nodes.
		bool countUp = false;
		for (long i=0;i<count;i++)
		{
			char *nodeId = shape->GetNodeId(i);
			gosASSERT(nodeId != nullptr);
		
			char *animScan = reinterpret_cast<char *>(aseContents);
			animScan = strstr(animScan,ASE_ANIMATION);
	
			char nodeName[512];
			mc2::fmt::to_buf(nodeName, "*NODE_NAME \"{}\"", mc2::fmt::safe(nodeId));
			while (animScan != nullptr)
			{
				animScan += strlen(ASE_ANIMATION);
				//------------------------------------------------------
				// We found a TM_ANIMATION Section.
				// Check if the VERY NEXT LINE is the correct NodeName
				char nextLine[1024];
				GetNextLine(animScan,nextLine);
	
				if (strstr(nextLine,nodeName) == nullptr)
				{
					animScan = strstr(animScan,ASE_ANIMATION);
				}
				else
				{
					animScan += strlen(nodeName);
					if (*animScan)
						animScan++;
					break;
				}
			}
	
			if (animScan == nullptr)
			{
				//No Animation Data for this Node.
				strcpy(listOfAnimation[i].nodeId,"NONE");
				listOfAnimation[i].numFrames = numFrames;
				listOfAnimation[i].frameRate = frameRate;
				listOfAnimation[i].tickRate = tickRate;
				listOfAnimation[i].quat = nullptr;
				listOfAnimation[i].pos = nullptr;
				listOfAnimation[i].shapeId = 0xffffffff;
			}
			else
			{
				//Start with No Animation Data for this Node.
				strcpy(listOfAnimation[i].nodeId,"NONE");
				listOfAnimation[i].numFrames = numFrames;
				listOfAnimation[i].frameRate = frameRate;
				listOfAnimation[i].tickRate = tickRate;
				listOfAnimation[i].quat = nullptr;
				listOfAnimation[i].pos = nullptr;
				listOfAnimation[i].shapeId = 0xffffffff;

				//---------------------------------
				// Check for positional data first!
				char* scanStart = animScan;
	
				char numData[512];
				char nextLine[1024];
				float timeStamp = firstFrame * tickRate;
	
				//----------------------------------------------------
				// Then the very NEXT LINE most be POS_TRACK data OR
				// there is ONLY rotational Data for this node.
				GetNextLine(animScan,nextLine);
				if (strstr(nextLine,ASE_ANIM_POS_HEADER) != nullptr)
				{
					animScan = strstr(animScan,ASE_ANIM_POS_HEADER);
					if (animScan)
					{
						countUp = true;
						animScan += strlen(ASE_ANIM_POS_HEADER);
		
						//-----------------------------------------------------------
						// We have positional data at least.  Store everything off.
						listOfAnimation[i].posStore.resize(numFrames);
						listOfAnimation[i].pos = listOfAnimation[i].posStore.data();
		
						strcpy(listOfAnimation[i].nodeId,nodeId);
						listOfAnimation[i].numFrames = numFrames;
						listOfAnimation[i].frameRate = frameRate;
						listOfAnimation[i].tickRate = tickRate;
						listOfAnimation[i].shapeId = 0xffffffff;
		
						glm::vec3 thisOffset = shape->GetNodeCenter(i);
		
						char LineData[1024];
						GetNextLine(animScan,LineData);
						animScan += strlen(LineData);
						if (*animScan)
							animScan++;
		
						for (long j=0;j<listOfAnimation[i].numFrames;j++)
						{
							char *scanData;
							mc2::fmt::to_buf(nodeName, "{} {:d}", mc2::fmt::safe(ASE_ANIM_POS_SAMPLE), mc2::fmt::as_i32(static_cast<int>(timeStamp)));
							scanData = strstr(LineData,nodeName);
							if (scanData && strspn(scanData + strlen(nodeName), "0123456789")) scanData = nullptr;
		
							if (scanData)
							{
								scanData += strlen(nodeName);
								if (*scanData)
									scanData++;
								const auto readSample = [&](float &value)
								{
									scanData = GetNumberData(scanData,numData);
									if (!scanData)
										return false;
									value = static_cast<float>(atof(numData));
									return true;
								};
								float offsetX = 0.0f, offsetZ = 0.0f, offsetY = 0.0f;
								if (!(readSample(offsetX) && readSample(offsetZ) && readSample(offsetY)))
								{
									MC2_LOG(Io, Error, "[ASE_ANIM_BAD] file={} node={} (position sample {} is incomplete; not loaded)", fileName, nodeId, j);
									destroy();
									free(aseContents);
									return -1;
								}
								thisOffset = glm::vec3(-offsetX, offsetY, offsetZ);
								GetNextLine(animScan,LineData);
								animScan += strlen(LineData);
								if (*animScan)
									animScan++;
							}
							else
							{
								//Otherwise Node Center did not move.  Use last Node Center
							}
		
							listOfAnimation[i].pos[j] = thisOffset;
							timeStamp += tickRate;
						}
					}
				}
											   
				//-------------------------------------------------------------
				// Check for rotational data. Again, use nextLine.
				
				//----------------------------------------------------
				// Then the very NEXT LINE most be POS_TRACK data OR
				// there is ONLY rotational Data for this node.
				GetNextLine(animScan,nextLine);
				if (strstr(nextLine,ASE_ANIM_ROT_HEADER) != nullptr)
				{
					animScan = scanStart;
					timeStamp = firstFrame * tickRate;
		
					animScan = strstr(animScan,ASE_ANIM_ROT_HEADER);
		
					if (animScan)
					{
						countUp = true;
						animScan += strlen(ASE_ANIM_ROT_HEADER);
		
						//-----------------------------------------------------------
						// We have rotational data at least.  Store everything off.
						listOfAnimation[i].quatStore.resize(numFrames);
						listOfAnimation[i].quat = listOfAnimation[i].quatStore.data();
		
						//-------------------------------------------
						// Setup basic variables.  May do this twice.
						strcpy(listOfAnimation[i].nodeId,nodeId);
						listOfAnimation[i].numFrames = numFrames;
						listOfAnimation[i].frameRate = frameRate;
						listOfAnimation[i].tickRate = tickRate;
		
						char LineData[1024];
						GetNextLine(animScan,LineData);
						animScan += strlen(LineData);
						if (*animScan)
							animScan++;
			
						for (long j=0;j<listOfAnimation[i].numFrames;j++)
						{
							char *scanData;
							mc2::fmt::to_buf(nodeName, "{} {:d}", mc2::fmt::safe(ASE_ANIM_ROT_SAMPLE), mc2::fmt::as_i32(static_cast<int>(timeStamp)));
							scanData = strstr(LineData,nodeName);
							if (scanData && strspn(scanData + strlen(nodeName), "0123456789")) scanData = nullptr;
		
							glm::quat thisFrame;
	
							float b=0.0f,c=0.0f,d=0.0f,phi=0.0f;
		
							if (scanData)
							{
								scanData += strlen(nodeName);
								if (*scanData)
									scanData++;
								const auto readSample = [&](float &value)
								{
									scanData = GetNumberData(scanData,numData);
									if (!scanData)
										return false;
									value = static_cast<float>(atof(numData));
									return true;
								};
								if (!(readSample(b) && readSample(c) && readSample(d) && readSample(phi)))
								{
									MC2_LOG(Io, Error, "[ASE_ANIM_BAD] file={} node={} (rotation sample {} is incomplete; not loaded)", fileName, nodeId, j);
									destroy();
									free(aseContents);
									return -1;
								}
		
								GetNextLine(animScan,LineData);
								animScan += strlen(LineData);
								if (*animScan)
									animScan++;
			
								//--------------------------------------------
								// MAX Writes out Quaternions as Angle, Axis.
								// Must Convert to real quaternion here.
								thisFrame.w = mc2::sim::math::cos(phi / 2.0f);
								thisFrame.x = b * mc2::sim::math::sin(phi / 2.0f);
								thisFrame.y = d * mc2::sim::math::sin(-phi / 2.0f);
								thisFrame.z = c * mc2::sim::math::sin(-phi / 2.0f);
							}
							else
							{
								//Otherwise rotation is 0.
								thisFrame.w = 1.0f;
								thisFrame.x = 0.0f;
								thisFrame.y = 0.0f;
								thisFrame.z = 0.0f;
							}
		
							if (!j)
							{
								thisFrame = glm::normalize(thisFrame);
								listOfAnimation[i].quat[j] = thisFrame;
							}
							else
							{
								thisFrame = glm::normalize(thisFrame);
								listOfAnimation[i].quat[j] = mc2::math::composeQuat(listOfAnimation[i].quat[j-1], thisFrame);
								listOfAnimation[i].quat[j] = glm::normalize(listOfAnimation[i].quat[j]);
							}
		
							timeStamp += tickRate;
						}
					}
				}
				
				countUp = false;
			}
		}
	
		free(aseContents);
		aseContents = nullptr;
		
		// 1177: a mod clip (anims.json) must not leave a binary copy in the base data/tgl.
		if (saveBinary && !mc2::vfs::matchDataActive()) SaveBinaryCopy(binaryFileName);
	}

	return(0);
}	

//-------------------------------------------------------------------------------
//This function copies the pointers to the animation data in this class to the
//TG_MultiShape being drawn.  Nothing else happens.
const char* TG_AnimateShape::MissingAnimationNode(TG_TypeMultiShape* shape) const
{
	for (long j = 0; j < count; ++j)
	{
		if (!listOfAnimation[j].quat && !listOfAnimation[j].pos) continue;
		bool found = false;
		for (long i = 0; i < shape->GetNumShapes(); ++i)
			if (S_stricmp(listOfAnimation[j].nodeId, shape->GetNodeId(i)) == 0) { found = true; break; }
		if (!found) return listOfAnimation[j].nodeId;
	}
	return nullptr;
}

void TG_AnimateShape::SetAnimationState (TG_MultiShapePtr shape)
{
	const auto& indices = shape->animationBinding_.bind(bindingId_, count, shape->GetNumShapes(),
		[&](long track, long node) { return S_stricmp(listOfAnimation[track].nodeId, shape->GetNodeId(node)) == 0; });
	// Clear pointers without invalidating the map. Public ClearAnimation invalidates.
	for (long i = 0; i < shape->GetNumShapes(); ++i)
		shape->SetCurrentAnimation(i, nullptr);
	for (long j = 0; j < count; ++j)
		shape->SetCurrentAnimation(indices[j], &listOfAnimation[j]);
}	


void TG_MultiShape::Touch(DWORD stampTurn) {
	for (long i = 0; i < numTG_Shapes; i++)
		if (listOfShapes[i].node)
			listOfShapes[i].node->Touch(stampTurn);
}

void TG_MultiShape::Touch() {
	for (long i = 0; i < numTG_Shapes; i++)
		if (listOfShapes[i].node)
			listOfShapes[i].node->Touch();
}
