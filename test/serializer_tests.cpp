#include <serialization/serializer.hpp>
#include <serialization/resource_provenance.hpp>
#include <identifications.hpp>
#include <objects/object.hpp>
#include <entity_component_system/mesh_system.hpp>
#include <entity_component_system/material_system.hpp>
#include <renderable/material.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

TEST(Serialization, TraversesNestedMaterialDocument)
{
	Serializer serializer;
	auto materials = serializer.sequence("material_system");
	auto material = materials.append_map();
	material.write("material_id", std::uint64_t{ 42 });
	material.write("name", "brass");
	auto colour = material.sequence("colour");
	colour.append(0.8);
	colour.append(0.6);
	colour.append(0.2);

	const auto document = Deserializer::parse(serializer.emit());
	const auto material_elements = document.child("material_system").elements();
	ASSERT_EQ(material_elements.size(), 1);
	EXPECT_EQ(material_elements[0].read<std::uint64_t>("material_id"), 42);
	EXPECT_EQ(material_elements[0].read<std::string>("name"), "brass");
	EXPECT_EQ(material_elements[0].child("colour").elements()[1].as<double>(), 0.6);
	EXPECT_EQ(material_elements[0].kind(), SerializationKind::Mapping);
	EXPECT_EQ(material_elements[0].keys(), (std::vector<std::string>{ "material_id", "name", "colour" }));
}

TEST(Serialization, RoundTripsScalarBoundariesAndNull)
{
	Serializer serializer;
	serializer.write("signed_min", std::numeric_limits<std::int64_t>::min());
	serializer.write("unsigned_max", std::numeric_limits<std::uint64_t>::max());
	serializer.write("signed_byte", std::numeric_limits<std::int8_t>::min());
	serializer.write("unsigned_byte", std::numeric_limits<std::uint8_t>::max());
	serializer.write("enabled", true);
	serializer.write("ratio", -1.25);
	serializer.write("owned", std::string("text"));
	serializer.write_null("nothing");

	const auto document = Deserializer::parse(serializer.emit());
	EXPECT_EQ(document.read<std::int64_t>("signed_min"), std::numeric_limits<std::int64_t>::min());
	EXPECT_EQ(document.read<std::uint64_t>("unsigned_max"), std::numeric_limits<std::uint64_t>::max());
	EXPECT_EQ(document.read<std::int8_t>("signed_byte"), std::numeric_limits<std::int8_t>::min());
	EXPECT_EQ(document.read<std::uint8_t>("unsigned_byte"), std::numeric_limits<std::uint8_t>::max());
	EXPECT_TRUE(document.read<bool>("enabled"));
	EXPECT_EQ(document.read<double>("ratio"), -1.25);
	EXPECT_EQ(document.read<std::string>("owned"), "text");
	EXPECT_EQ(document.child("nothing").kind(), SerializationKind::Null);
}

TEST(Serialization, RoundTripsNestedSequences)
{
	Serializer serializer;
	auto outer = serializer.map("outer");
	auto values = outer.sequence("values");
	values.append(1);
	values.append_null();
	auto nested = values.append_sequence();
	nested.append("last");

	const auto document = Deserializer::parse(serializer.emit());
	const auto elements = document.child("outer").child("values").elements();
	ASSERT_EQ(elements.size(), 3);
	EXPECT_EQ(elements[0].as<int>(), 1);
	EXPECT_EQ(elements[1].kind(), SerializationKind::Null);
	EXPECT_EQ(elements[2].elements()[0].as<std::string>(), "last");
}

TEST(Serialization, ReportsPathsForInvalidOperations)
{
	Serializer serializer;
	auto materials = serializer.sequence("material_system");
	auto material = materials.append_map();
	material.write("material_id", 7);

	try {
		material.write("material_id", 8);
		FAIL() << "Expected duplicate write to fail";
	} catch (const SerializationError& error) {
		EXPECT_NE(std::string(error.what()).find("$.material_system[0].material_id"), std::string::npos);
	}

	const auto document = Deserializer::parse(serializer.emit());
	EXPECT_THROW((void)document.child("missing"), SerializationError);
	try {
		(void)document.child("material_system").elements()[0].read<bool>("material_id");
		FAIL() << "Expected type mismatch to fail";
	} catch (const SerializationError& error) {
		EXPECT_NE(std::string(error.what()).find("$.material_system[0].material_id"), std::string::npos);
	}
	EXPECT_THROW((void)Deserializer::parse("mapping: [unterminated"), SerializationError);
}

TEST(Serialization, GenericIdCounterCanBeSetExplicitly)
{
	using TestID = GenericID<class SerializationCounterTestTag>;
	TestID::set_next_id(42);
	EXPECT_EQ(TestID::get_next_id(), 42);
	EXPECT_EQ(TestID::generate_new_id().get_underlying(), 42);
	EXPECT_EQ(TestID::generate_new_id().get_underlying(), 43);
}

TEST(Serialization, GenericIdConcurrentAllocationsAreUnique)
{
	using TestID = GenericID<class SerializationConcurrentCounterTestTag>;
	constexpr size_t thread_count = 8;
	constexpr size_t ids_per_thread = 4096;
	std::vector<std::vector<uint64_t>> allocated(thread_count);
	std::vector<std::thread> workers;
	workers.reserve(thread_count);
	for (size_t thread = 0; thread < thread_count; ++thread)
	{
		workers.emplace_back([thread, &allocated]
		{
			auto& ids = allocated[thread];
			ids.reserve(ids_per_thread);
			for (size_t index = 0; index < ids_per_thread; ++index)
				ids.push_back(TestID::generate_new_id().get_underlying());
		});
	}
	for (auto& worker : workers)
		worker.join();

	std::unordered_set<uint64_t> unique_ids;
	for (const auto& ids : allocated)
		unique_ids.insert(ids.begin(), ids.end());
	EXPECT_EQ(unique_ids.size(), thread_count * ids_per_thread);
}
