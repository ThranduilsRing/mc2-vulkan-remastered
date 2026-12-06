// See missile_model.h.
#include "missile_model.h"
#include "../Gates/render_options.h"
#include "../mclib/file.h"
#include "../mclib/paths.h"
#include "../mclib/fullpathfilename.h"
#include "../GameOS/include/gameos.hpp"

namespace mc2::missile_model {

bool enabled() { return mc2::options::current().missileModels; }

static bool readAll(const char* dir, const char* base, const char* ext, std::vector<char>& out)
{
	FullPathFileName path;
	path.init(dir, base, ext);
	File f;
	if (f.open(path) != NO_ERR) return false;
	out.resize(f.fileSize());
	const long got = out.empty() ? 0 : f.read(reinterpret_cast<MemoryPtr>(out.data()), static_cast<long>(out.size()));
	f.close();
	return got == static_cast<long>(out.size()) && !out.empty();
}

const Loaded* load(Kind kind)
{
	static Loaded slots[static_cast<int>(Kind::Count)];
	static bool tried[static_cast<int>(Kind::Count)] = {};
	const int k = static_cast<int>(kind);
	if (k < 0 || k >= static_cast<int>(Kind::Count)) return nullptr;
	if (!tried[k])
	{
		tried[k] = true;
		const ModelDesc& d = kModels[k];
		std::vector<char> ase, tga;
		if (readAll(tglPath, d.aseBase, ".ase", ase) && readAll(artPath, d.texBase, ".tga", tga))
		{
			slots[k].mesh = buildMesh(std::string_view(ase.data(), ase.size()), d.components, d.scale);
			if (!slots[k].mesh.tris.empty())
			{
				slots[k].texture = gos_NewTextureFromMemory(gos_Texture_Solid, ".tga", reinterpret_cast<BYTE*>(tga.data()),
					static_cast<DWORD>(tga.size()), 0);
				slots[k].ok = true;
			}
		}
	}
	return slots[k].ok ? &slots[k] : nullptr;
}
}
