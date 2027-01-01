#include "doctest.h"
#include "agent_observation.h"

TEST_CASE("Agent observation: contact level of every status")
{
	const int in[] = {CONTACT_NONE, CONTACT_SENSOR_QUALITY_1, CONTACT_SENSOR_QUALITY_2, CONTACT_SENSOR_QUALITY_3, CONTACT_SENSOR_QUALITY_4, CONTACT_VISUAL};
	const int want[] = {0, 1, 1, 1, 1, 2};
	for (int i = 0; i < 6; ++i) CHECK(contactLevel(in[i]) == want[i]);
}

TEST_CASE("Agent observation: own units ordered by part id")
{
	Observation o;
	o.team = 1; o.commander = 0;
	ObsUnit a; a.part = 9; a.team = 1; a.unitClass = 2;
	ObsUnit b; b.part = 3; b.team = 1; b.unitClass = 2; b.x = 1.5f;
	o.own = {a, b};
	CHECK(json(o) ==
		"{\"v\":1,\"tick\":0,\"time\":0.00,\"team\":1,\"commander\":0,\"own\":["
		"{\"part\":3,\"team\":1,\"commander\":-1,\"class\":2,\"x\":1.50,\"y\":0.00,\"z\":0.00,\"rot\":0.00,\"strength\":0.00,\"lost\":false,\"order\":0},"
		"{\"part\":9,\"team\":1,\"commander\":-1,\"class\":2,\"x\":0.00,\"y\":0.00,\"z\":0.00,\"rot\":0.00,\"strength\":0.00,\"lost\":false,\"order\":0}"
		"],\"contacts\":[]}");
}

TEST_CASE("Agent observation: a sensed contact carries no class and no team")
{
	Observation o;
	ObsContact c; c.part = 5; c.level = 1;
	o.contacts.push_back(c);
	CHECK(json(o).find("{\"part\":5,\"team\":-1,\"level\":1,\"x\":0.00,\"y\":0.00,\"class\":-1}") != std::string::npos);
}

TEST_CASE("Agent observation: empty record is valid")
{
	const std::string s = json(Observation{});
	CHECK(s.rfind("{\"v\":1,", 0) == 0);
	CHECK(s.find("\"own\":[]") != std::string::npos);
	CHECK(s.find("\"contacts\":[]") != std::string::npos);
}

TEST_CASE("Agent observation: two decimals and no negative zero")
{
	Observation o;
	ObsUnit u; u.x = 1.005f; u.y = -0.004f;
	o.own.push_back(u);
	const std::string s = json(o);
	CHECK(s.find("\"x\":1.0") != std::string::npos);
	CHECK(s.find("\"y\":0.00") != std::string::npos);
	CHECK(s.find("-0.00") == std::string::npos);
}
