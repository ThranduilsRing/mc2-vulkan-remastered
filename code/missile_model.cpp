// See missile_model.h.
#include "missile_model.h"
#include "../Gates/render_options.h"
#include "../Gates/gate.h"
#include "../mclib/file.h"
#include "../mclib/paths.h"
#include "../mclib/cident.h"
#include "../mclib/mc2_czstring.h"
#include <optional>

namespace mc2::missile_model {

bool enabled() { return mc2::options::current().missileModels; }

int rocketsPerBolt(std::string_view weaponName) {
	return rocketsPerBolt(weaponName, mc2::gate::get<"MC2_MISSILE_SALVO_PER_BOLT">());
}

// Trimmed stock missile meshes shipped in the repo (the stock .ase sources are not in an install; tgl.fst holds only compiled .tgl).
static const char* const kMeshDir = "data\\missile_models\\";

// The authored mech-lab rack models are many times a flying rocket's size: a rocket reads at the size of one launcher tube.
static constexpr float kRocketScale = 0.084f;   // owner 12-07: "a tad too big ... adjust down 10%" (was 0.093)

// A file's bytes; nullopt when it is missing, empty or short.
static std::optional<std::vector<char>> readAll(mc2::czstring dir, mc2::czstring base, mc2::czstring ext)
{
	FullPathFileName path;
	path.init(dir, base, ext);
	File f;
	if (f.open(path) != NO_ERR) return std::nullopt;
	std::vector<char> out;
	out.resize(f.fileSize());
	const long got = out.empty() ? 0 : f.read(reinterpret_cast<MemoryPtr>(out.data()), static_cast<long>(out.size()));
	f.close();
	if (got != static_cast<long>(out.size()) || out.empty()) return std::nullopt;
	return out;
}

std::optional<std::reference_wrapper<const Loaded>> load(Kind kind)
{
	static Loaded slots[static_cast<int>(Kind::Count)];
	static bool tried[static_cast<int>(Kind::Count)] = {};
	const int k = static_cast<int>(kind);
	if (k < 0 || k >= static_cast<int>(Kind::Count)) return std::nullopt;
	if (!tried[k])
	{
		tried[k] = true;
		const ModelDesc& d = kModels[k];
		const auto ase = readAll(kMeshDir, d.aseBase, ".ase");
		// The stock texture ships beside the mesh: the same-named art in data/art is a mech-lab icon that installs and mods replace
		// (a seeded install's 256 px icons turned every rocket body black); the art path stays as the fallback.
		auto tga = readAll(kMeshDir, d.texBase, ".tga");
		if (!tga) tga = readAll(artPath, d.texBase, ".tga");
		if (ase && tga)
		{
			slots[k].mesh = buildMesh(std::string_view(ase->data(), ase->size()), d.components, d.scale * kRocketScale);
			if (!slots[k].mesh.tris.empty())
			{
				bakeAlbedo(slots[k].mesh, decodeTga(std::string_view(tga->data(), tga->size())));
				slots[k].ok = true;
			}
		}
	}
	if (!slots[k].ok) return std::nullopt;
	return std::cref(slots[k]);
}
}
