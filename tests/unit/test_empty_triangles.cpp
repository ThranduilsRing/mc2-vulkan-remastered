#include "doctest.h"
#include "tgl.h"

#include <vector>

TEST_CASE("empty triangles: two equal corner numbers are left out")
{
	using namespace mc2::tgl;
	std::vector<TG_TypeVertex> vertices(3);
	for (int i = 0; i < 3; ++i)
	{
		vertices[i].position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
		vertices[i].normal = glm::vec3(0.0f, 0.0f, 1.0f);
		vertices[i].aRGBLight = 0xffffffffu;
	}
	TG_TypeTriangle triangle{};
	triangle.Vertices[0] = 0;
	triangle.Vertices[1] = 0;
	triangle.Vertices[2] = 1;
	CHECK(isEmptyTriangle(triangle, vertices.data(), vertices.size()));
	std::vector<TG_TypeTriangle> triangles(1, triangle);
	CHECK(removeEmptyTriangles(triangles, vertices.data(), vertices.size()) == 1);
	CHECK(triangles.empty());
	CHECK(vertices.size() == 3);
}

TEST_CASE("empty triangles: bit-identical positions in one node are left out")
{
	using namespace mc2::tgl;
	std::vector<TG_TypeVertex> vertices(3);
	vertices[0].position = glm::vec3(1.0f, 2.0f, 3.0f);
	vertices[1].position = glm::vec3(1.0f, 2.0f, 3.0f);
	vertices[2].position = glm::vec3(4.0f, 5.0f, 6.0f);
	for (auto& vertex : vertices)
	{
		vertex.normal = glm::vec3(0.0f, 0.0f, 1.0f);
		vertex.aRGBLight = 0xffffffffu;
	}
	TG_TypeTriangle triangle{};
	triangle.Vertices[0] = 0;
	triangle.Vertices[1] = 1;
	triangle.Vertices[2] = 2;
	CHECK(isEmptyTriangle(triangle, vertices.data(), vertices.size()));
	std::vector<TG_TypeTriangle> triangles(1, triangle);
	CHECK(removeEmptyTriangles(triangles, vertices.data(), vertices.size()) == 1);
	CHECK(triangles.empty());
}

TEST_CASE("empty triangles: a thin real triangle stays and remaining order stays")
{
	using namespace mc2::tgl;
	std::vector<TG_TypeVertex> vertices(6);
	const glm::vec3 positions[6] = {
		glm::vec3(0.0f, 0.0f, 0.0f),
		glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(2.0f, 0.000001f, 0.0f),
		glm::vec3(3.0f, 0.0f, 0.0f),
		glm::vec3(3.0f, 0.0f, 0.0f),
		glm::vec3(4.0f, 0.0f, 0.0f)
	};
	for (int i = 0; i < 6; ++i)
	{
		vertices[i].position = positions[i];
		vertices[i].normal = glm::vec3(0.0f, 0.0f, 1.0f);
		vertices[i].aRGBLight = 0xffffffffu;
	}
	TG_TypeTriangle realA{};
	realA.Vertices[0] = 0;
	realA.Vertices[1] = 1;
	realA.Vertices[2] = 2;
	TG_TypeTriangle empty{};
	empty.Vertices[0] = 3;
	empty.Vertices[1] = 4;
	empty.Vertices[2] = 5;
	TG_TypeTriangle realB{};
	realB.Vertices[0] = 0;
	realB.Vertices[1] = 2;
	realB.Vertices[2] = 1;
	CHECK_FALSE(isEmptyTriangle(realA, vertices.data(), vertices.size()));
	CHECK(isEmptyTriangle(empty, vertices.data(), vertices.size()));
	std::vector<TG_TypeTriangle> triangles = { realA, empty, realB };
	CHECK(removeEmptyTriangles(triangles, vertices.data(), vertices.size()) == 1);
	REQUIRE(triangles.size() == 2);
	CHECK(triangles[0].Vertices[0] == realA.Vertices[0]);
	CHECK(triangles[0].Vertices[1] == realA.Vertices[1]);
	CHECK(triangles[0].Vertices[2] == realA.Vertices[2]);
	CHECK(triangles[1].Vertices[0] == realB.Vertices[0]);
	CHECK(triangles[1].Vertices[1] == realB.Vertices[1]);
	CHECK(triangles[1].Vertices[2] == realB.Vertices[2]);
	CHECK(vertices.size() == 6);
}
