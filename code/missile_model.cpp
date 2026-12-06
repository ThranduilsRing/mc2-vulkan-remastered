// See missile_model.h.
#include "missile_model.h"
#include "../Gates/render_options.h"
#include "../mclib/file.h"
#include "../mclib/paths.h"
#include "../mclib/cident.h"

namespace mc2::missile_model {

bool enabled() { return mc2::options::current().missileModels; }

// Trimmed stock missile meshes shipped in the repo (the stock .ase sources are not in an install; tgl.fst holds only compiled .tgl).
static const char* const kMeshDir = "data\\missile_models\\";

// The authored mech-lab rack models are many times a flying rocket's size: a rocket reads at the size of one launcher tube.
static float readDiagScale() { const char* v = std::getenv("MC2_MMDIAG_SCALE"); return v ? static_cast<float>(std::atof(v)) : 0.093f; }   // TEMP diag
static float s_scale = readDiagScale();
float diagScale() { return s_scale; }   // TEMP diag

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
		if (readAll(kMeshDir, d.aseBase, ".ase", ase) && readAll(artPath, d.texBase, ".tga", tga))
		{
			slots[k].mesh = buildMesh(std::string_view(ase.data(), ase.size()), d.components, d.scale * s_scale);
			if (!slots[k].mesh.tris.empty())
			{
				bakeAlbedo(slots[k].mesh, decodeTga(std::string_view(tga.data(), tga.size())));
				slots[k].ok = true;
			}
		}
	}
	return slots[k].ok ? &slots[k] : nullptr;
}
}
