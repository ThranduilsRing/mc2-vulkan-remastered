// B7o.1 (+ B7o.6b real TG_TypeShape cleanup at the end): TG_TypeNode has a virtual destructor, so a TG_TypeShape-like derived node deleted through a TG_TypeNode* runs its own
// destructor once, and the explicit destroy() (idempotent) plus the destructor's destroy() release the stores exactly once.
#include "doctest.h"
#include "tgl.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "tg_type_helpers.inc"
#include "tg_type_node_helper.inc"
#include "tg_type_shape_helper.inc"

// The remaining out-of-line virtuals live in tgl_types.cpp (GL/GameOS dependent); this binary stubs them.
void TG_TypeNode::destroy (void) { init(); }
std::unique_ptr<TG_Shape> TG_TypeNode::CreateFrom (void) { return nullptr; }
bool TG_TypeNode::LoadBinaryCopy (File&) { return true; }
void TG_TypeNode::SaveBinaryCopy (File&) {}

namespace {
int g_derivedDtors = 0;
int g_releases = 0;       // times destroy() found something to release
int g_destroyCalls = 0;

// Mirrors TG_TypeShape: owns vector stores, destroy() swaps them out (idempotent), the destructor calls destroy().
class CountingShape : public TG_TypeNode
{
	std::vector<int> store{1, 2, 3};
public:
	void destroy (void) override
	{
		++g_destroyCalls;
		if (!store.empty()) ++g_releases;
		std::vector<int>().swap(store);
	}
	~CountingShape (void) override { destroy(); ++g_derivedDtors; }
};
void reset() { g_derivedDtors = g_releases = g_destroyCalls = 0; }
}

static_assert(std::has_virtual_destructor_v<TG_TypeNode>, "TG_TypeNode must be deletable through the base pointer");
static_assert(std::has_virtual_destructor_v<TG_TypeShape>, "TG_TypeShape inherits the virtual destructor");

TEST_CASE("TG_TypeNode: delete through the base runs the derived destructor once")
{
	reset();
	TG_TypeNode* n = new CountingShape;
	delete n;
	CHECK(g_derivedDtors == 1);
	CHECK(g_destroyCalls == 1);
	CHECK(g_releases == 1);
}

TEST_CASE("TG_TypeNode: explicit destroy() before delete releases once (idempotent)")
{
	reset();
	TG_TypeNode* n = new CountingShape;
	n->destroy();
	CHECK(g_releases == 1);
	delete n;
	CHECK(g_derivedDtors == 1);
	CHECK(g_destroyCalls == 2);  // the old msl_load pattern: both calls run, the second finds nothing
	CHECK(g_releases == 1);      // the stores were released exactly once
}

TEST_CASE("TG_TypeNode: a bare helper node deletes through the base without a derived destructor")
{
	TG_TypeNode* n = new TG_TypeNode;
	n->init();
	delete n;
	CHECK(true);
}

// ---------------------------------------------------------------------------------------------------------------------------
// B7o.6b: REAL TG_TypeShape cleanup. TG_TypeShape::destroy() is the production body (mclib/tgl_typeshape_destroy.cpp, linked
// into this binary). A probe subclass only fills the protected stores; the node is owned by a unique_ptr<TG_TypeNode> exactly
// as TG_TypeMultiShape::typeNodeStore owns it.
namespace {
class TypeShapeProbe : public TG_TypeShape
{
public:
	static TypeShapeProbe* last;
	TypeShapeProbe()
	{
		last = this;
		typeVertexStore.resize(4);
		listOfTypeVertices = typeVertexStore.data();
		typeTriangleStore.resize(2);
		listOfTypeTriangles = typeTriangleStore.data();
		tinyTextureStore.resize(1);
		listOfTextures = tinyTextureStore.data();
		numTypeVertices = 4;
		numTypeTriangles = 2;
		numTextures = 1;
	}
	bool released() const
	{
		return typeVertexStore.empty() && typeVertexStore.capacity() == 0 && typeTriangleStore.capacity() == 0 && tinyTextureStore.capacity() == 0 &&
			listOfTypeVertices == nullptr && listOfTypeTriangles == nullptr && listOfTextures == nullptr && numTypeVertices == 0 && numTypeTriangles == 0 &&
			numTextures == 0;
	}
};
TypeShapeProbe* TypeShapeProbe::last = nullptr;
}

// The other TG_TypeShape virtuals live in tgl_types.cpp (GL/GameOS dependent); they are never called here.
long TG_TypeShape::ParseASEFile (BYTE*, const char*) { return 0; }
long TG_TypeShape::SetTextureHandle (DWORD, DWORD) { return 0; }
long TG_TypeShape::SetTextureAlpha (DWORD, bool) { return 0; }
void TG_TypeShape::CreateListOfTextures (TG_TexturePtr, DWORD) {}
void TG_TypeShape::movePosRelativeCenterNode (void) {}
std::unique_ptr<TG_Shape> TG_TypeShape::CreateFrom (void) { return nullptr; }
bool TG_TypeShape::LoadBinaryCopy (File&) { return true; }
void TG_TypeShape::SaveBinaryCopy (File&) {}

TEST_CASE("TG_TypeShape: the real destroy() empties the stores, through a unique_ptr<TG_TypeNode>")
{
	{
		std::unique_ptr<TG_TypeNode> owner = std::make_unique<TypeShapeProbe>();
		TypeShapeProbe* probe = TypeShapeProbe::last;
		REQUIRE(probe != nullptr);
		CHECK_FALSE(probe->released());
        const auto staleId = probe->stableId();
        CHECK(TglNodeRegistry::get().resolve({staleId.value}) == probe);

		// A second destroy() is a no-op: the stores are already empty.
		owner->destroy();
		CHECK(probe->released());
        CHECK(TglNodeRegistry::get().resolve({staleId.value}) == nullptr);
        CHECK(probe->stableId() != staleId);
		owner->destroy();
		CHECK(probe->released());
	}   // the owner's destructor runs ~TG_TypeShape -> destroy() a third time

	{
		std::vector<std::unique_ptr<TG_TypeNode>> store;
		store.push_back(std::make_unique<TypeShapeProbe>());
		store.push_back(std::make_unique<TG_TypeNode>());
		store.push_back(nullptr);  // an aborted load leaves empty slots
		std::vector<std::unique_ptr<TG_TypeNode>>().swap(store);  // TG_TypeMultiShape::destroy releases the owners this way
	}
}

TEST_CASE("TG_TypeNode/TypeShape: truncated TM_POS coordinates are refused before reading past the buffer")
{
	char number[16];
	char *cursor = GetNumberData(const_cast<char*>("0"), number, sizeof(number));
	REQUIRE(cursor != nullptr);
	CHECK(std::strcmp(number, "0") == 0);
	CHECK(*cursor == '\0');
	CHECK(GetNumberData(cursor, number, sizeof(number)) == nullptr);
	CHECK(number[0] == '\0');

	TG_TypeNode node;
	node.init();
	std::string truncatedAtFirst = "*NODE_NAME \"part\"\n*TM_POS 0";
	CHECK(node.MakeFromHelper(reinterpret_cast<BYTE*>(truncatedAtFirst.data()), "trunc.ase") == -1);
	std::string truncatedAtSecond = "*NODE_NAME \"part\"\n*TM_POS 1 2";
	CHECK(node.MakeFromHelper(reinterpret_cast<BYTE*>(truncatedAtSecond.data()), "trunc.ase") == -1);
	std::string valid = "*NODE_NAME \"part\"\n*TM_POS 1 2 3\n";
	CHECK(node.MakeFromHelper(reinterpret_cast<BYTE*>(valid.data()), "valid.ase") == 0);
	CHECK(node.GetNodeCenter().x == -1.0f);
	CHECK(node.GetNodeCenter().z == 2.0f);
	CHECK(node.GetNodeCenter().y == 3.0f);

	TG_TypeShape shape;
	std::string shapeTruncated = "*NODE_NAME \"part\"\n*TM_POS 1";
	CHECK(shape.MakeFromHelper(reinterpret_cast<BYTE*>(shapeTruncated.data()), "trunc.ase") == -1);
	std::string shapeValid = "*NODE_NAME \"part\"\n*TM_POS 1 2 3\n";
	CHECK(shape.MakeFromHelper(reinterpret_cast<BYTE*>(shapeValid.data()), "valid.ase") == 0);
	CHECK(shape.GetNodeCenter().z == 2.0f);
}
