#pragma once
#include "component/scene_dobj_visibility.hpp"
#include "component/vr/gameplay/full_body_ik.hpp"
#include "component/vr/gameplay/full_body_policy.hpp"
#include "component/vr/gameplay/lamp_shadow_table.hpp"
#include "component/vr/gameplay/weapon_holding.hpp"
#include <vector>

namespace full_body_tests
{
	using namespace vr::gameplay;
	using namespace vr::gameplay::full_body;

	struct skeleton
	{
		std::vector<std::string_view> names;
		std::vector<int> parents;
		std::vector<bone> binds;
		void add(std::string_view name, int parent, vec at, quat rotation = {0, 0, 0, 1})
		{ names.push_back(name); parents.push_back(parent); binds.push_back({rotation, at, 2.f}); }
		bool bind(body_rig& out) const { return build_body_rig(names, parents, binds, out); }
		int find(std::string_view name) const
		{ for (std::size_t i = 0; i < names.size(); ++i) if (names[i] == name) return int(i); return -1; }
	};

	// A standing squad member with arbitrary bone axes.
	inline skeleton squad_member()
	{
		struct joint { std::string_view name; int parent; vec at; };
		const std::array<joint, 25> joints{{
			{"tag_origin", -1, {0, 0, 0}}, {"j_mainroot", 0, {0, 0, 38}},
			{"j_hip_le", 1, {0, 4, 37}}, {"j_hip_ri", 1, {0, -4, 37}},
			{"j_spinelower", 1, {0, 0, 41}}, {"j_knee_le", 2, {.6f, 4.3f, 20}}, {"j_knee_ri", 3, {.6f, -4.3f, 20}},
			{"j_spineupper", 4, {0, 0, 46}}, {"j_ankle_le", 5, {-.6f, 4.6f, 4}}, {"j_ankle_ri", 6, {-.6f, -4.6f, 4}},
			{"j_spine4", 7, {-.5f, 0, 51}}, {"j_ball_le", 8, {5, 4.8f, 1.2f}}, {"j_ball_ri", 9, {5, -4.8f, 1.2f}},
			{"j_clavicle_le", 10, {0, 1, 56}}, {"j_clavicle_ri", 10, {0, -1, 56}}, {"j_neck", 10, {0, 0, 59}},
			{"j_shoulder_le", 13, {0, 7, 56}}, {"j_shoulder_ri", 14, {0, -7, 56}}, {"j_head", 15, {0, 0, 62}},
			{"j_elbow_le", 16, {-.5f, 14, 47.5f}}, {"j_elbow_ri", 17, {-.5f, -14, 47.5f}},
			{"j_wrist_le", 19, {.5f, 20, 39.5f}}, {"j_wrist_ri", 20, {.5f, -20, 39.5f}},
			{"j_index_le", 21, {1, 22.5f, 36}}, {"j_index_ri", 22, {1, -22.5f, 36}}}};
		skeleton out;
		for (std::size_t i = 0; i < joints.size(); ++i)
			out.add(joints[i].name, joints[i].parent, joints[i].at, hands::normalize({.1f * float(i % 5), .3f, -.2f * float(i % 3), 1}));
		return out;
	}

	// The same body as mods' "viewbody": the arms hang from the camera and come
	// before the spine. Optionally turned and moved away from the origin.
	inline skeleton first_person_body(float yaw = 0, vec moved = {})
	{
		const auto source = squad_member();
		skeleton out;
		std::vector<int> index(source.names.size(), -1);
		const auto copy = [&](std::size_t i, int parent) { index[i] = int(out.names.size()); out.add(source.names[i], parent, source.binds[i].position, source.binds[i].rotation); };
		copy(0, -1); copy(1, 0);
		out.add("tag_view", 0, {0, 0, 60}); out.add("tag_ads", 2, {0, 0, 60}); out.add("tag_torso", 3, {0, 0, 60});
		for (const bool arms : {true, false}) for (std::size_t i = 2; i < source.names.size(); ++i)
		{
			const auto has = [&](std::string_view text) { return source.names[i].find(text) != std::string_view::npos; };
			if ((has("clavicle") || has("shoulder") || has("elbow") || has("wrist") || has("index")) != arms) continue;
			copy(i, has("clavicle") ? 4 : index[std::size_t(source.parents[i])]);
		}
		for (auto& b : out.binds) b = {hands::normalize(hands::multiply(yaw_quat(yaw), b.rotation)), hands::add(hands::rotate(yaw_quat(yaw), b.position), moved), 2.f};
		return out;
	}

	template <class Check> void run(const Check& check)
	{
		const auto apart = [](vec a, vec b) { return hands::length(hands::sub(a, b)); };
		const auto ordinary = squad_member();
		body_rig native{};
		check(ordinary.bind(native), "full body binds a squad member");
		bool in_order = true;
		for (int i = 0; i < native.count; ++i) in_order &= native.order[i] == i && apart(native.bind[i].position, ordinary.binds[i].position) == 0;
		check(in_order, "ordinary bodies keep their hierarchy and bind pose");

		const auto run_solver = [&](const skeleton& model, float offset, std::vector<bone>& pose, float drop = 0)
		{
			body_rig rig{};
			if (!model.bind(rig)) return false;
			solver ik;
			solver_input in{};
			in.head_position = {100, 50, 70}; in.ground_z = 10; in.back_offset_meters = offset;
			in.vr_arm_valid = {true, true};
			in.vr_arm_shoulder = {{{98, 57, 62}, {98, 43, 62}}};
			in.vr_arm_elbow = {{{104, 60, 54}, {104, 40, 54}}};
			in.vr_arm_wrist = {{{114, 56, 56}, {114, 44, 56}}};
			pose.assign(std::size_t(rig.count), {});
			for (auto* joints : {&in.vr_arm_shoulder, &in.vr_arm_elbow, &in.vr_arm_wrist}) for (auto& p : *joints) p[2] -= drop;
			in.head_position[2] -= drop;
			in.ducked = drop > 0;
			if (drop > 0) { in.head_forward = {.8f, 0, -.6f}; in.head_up = {.6f, 0, .8f}; }
			solver_output out{};
			bool ok = true;
			for (int frame = 0; frame < 40; ++frame) { in.head_position[0] += .8f; for (auto* joints : {&in.vr_arm_shoulder, &in.vr_arm_elbow, &in.vr_arm_wrist}) for (auto& p : *joints) p[0] += .8f; ok &= ik.solve(rig, in, pose, out); }
			return ok;
		};
		std::vector<bone> reference;
		check(run_solver(ordinary, 0, reference), "full body solves a squad member");
		for (const auto& model : {first_person_body(), first_person_body(2.1f, {30, -20, -60})})
		{
			std::vector<bone> pose;
			bool same = run_solver(model, 0, pose);
			for (std::size_t i = 0; same && i < ordinary.names.size(); ++i)
			{
				const auto j = std::size_t(model.find(ordinary.names[i]));
				same = i == 0 || apart(reference[i].position, pose[j].position) < .02f;
			}
			check(same, "a first-person body takes the same pose as a squad member");
		}
		{
			auto model = first_person_body();
			for (auto& name : model.names) if (name == "j_spinelower" || name == "j_spineupper") name = "j_other";
			std::vector<bone> pose;
			bool finite = run_solver(model, 0, pose);
			for (const auto& b : pose) for (float x : b.position) finite &= std::isfinite(x) && std::abs(x) < 300;
			check(finite, "a body with one spine bone is still solved");
			auto bad = ordinary; bad.names[5] = "missing";
			auto unnamed = ordinary; unnamed.names[1] = "missing";
			body_rig rig{};
			check(!bad.bind(rig) && rig.rejection && !unnamed.bind(rig) && rig.rejection && ordinary.bind(rig) && !rig.rejection,
				"full body rejects missing legs or pelvis and says why");
		}
		// Bodies made for the first-person camera may leave out the upper spine and neck.
		for (const int kept : {2, 1, 0})
		{
			auto model = first_person_body();
			for (auto& name : model.names)
				if (name == "j_spine4" || name == "j_neck" || name == "j_head" || (name == "j_spineupper" && kept < 2) || (name == "j_spinelower" && kept < 1)) name = "j_other";
			body_rig rig{};
			bool good = model.bind(rig) && !rig.has_spine4;
			for (const float drop : {0.f, 20.f})
			{
				std::vector<bone> pose, expected;
				good = run_solver(ordinary, 0, expected, drop) && run_solver(model, 0, pose, drop) && good;
				for (const std::string_view name : {"j_mainroot", "j_hip_le", "j_hip_ri", "j_knee_le", "j_knee_ri", "j_ankle_le", "j_ankle_ri",
					"j_shoulder_le", "j_shoulder_ri", "j_elbow_le", "j_elbow_ri", "j_wrist_le", "j_wrist_ri"})
					good = good && apart(expected[std::size_t(ordinary.find(name))].position, pose[std::size_t(model.find(name))].position) < 2.5f;
			}
			check(good, "a body without upper spine bones stands and crouches like a squad member");
		}
		for (const float drop : {0.f, 20.f}) for (const auto& model : {ordinary, first_person_body(2.1f, {30, -20, -60})})
		{
			// The upper arm stays on the shoulder, the forearm turns back inside it and
			// the hand hangs inside the chest. Nothing else moves.
			body_rig rig{};
			std::vector<bone> pose;
			bool hidden = model.bind(rig) && run_solver(model, 0, pose, drop);
			auto folded = pose;
			fold_arms(rig, 60.f / (rig.neck_height + 5.f), folded);
			const auto chest = std::size_t(model.find("j_spine4")), hips = std::size_t(model.find("j_mainroot"));
			for (std::size_t i = 0; hidden && i < folded.size(); ++i)
			{
				const auto name = model.names[i];
				const auto has = [&](std::string_view text) { return name.find(text) != std::string_view::npos; };
				if (!has("wrist") && !has("index") && !has("j_head"))
				{ hidden = apart(folded[i].position, pose[i].position) < .001f; continue; }
				const auto top = folded[chest].position, line = hands::sub(folded[hips].position, top);
				const auto offset = hands::sub(folded[i].position, top);
				const float along = hands::dot(offset, line) / hands::dot(line, line);
				hidden = along > -.4f && along < 1.f && apart(offset, hands::scale(line, along)) < 6;
			}
			const auto reach = [&](const std::vector<bone>& p, std::string_view a, std::string_view b) { return apart(p[std::size_t(model.find(a))].position, p[std::size_t(model.find(b))].position); };
			check(hidden && std::abs(reach(folded, "j_wrist_le", "j_index_le") - reach(pose, "j_wrist_le", "j_index_le")) < .01f, "hands which cannot be cut off are put into the chest");
			bool inside = true;
			for (int side = 0; side < 2 && hidden; ++side)
			{
				const auto& arm = rig.arms[side];
				const auto way = [&](int bone, hands::vec v) { return hands::unit(hands::rotate(hands::normalize(hands::multiply(folded[bone].rotation, hands::conjugate(rig.bind[bone].rotation))), v)); };
				const auto upper = hands::unit(hands::sub(folded[arm.shoulder].position, folded[arm.elbow].position));
				inside &= hands::dot(way(arm.elbow, hands::sub(rig.bind[arm.wrist].position, rig.bind[arm.elbow].position)), upper) > .999f;
				inside &= apart(way(arm.shoulder, {0, 0, 1}), hands::unit(hands::rotate(hands::normalize(hands::multiply(pose[arm.shoulder].rotation, hands::conjugate(rig.bind[arm.shoulder].rotation))), {0, 0, 1}))) < .001f;
			}
			check(inside, "forearms which cannot be cut off turn back inside the upper arms");
			auto pulled = pose;
			fold_arms(rig, 60.f / (rig.neck_height + 5.f), pulled, {4.f, 6.f});
			const auto below = [&](int bone, int root) { while (bone >= 0 && bone != root) bone = rig.parent[bone]; return bone >= 0; };
			bool back = hidden;
			for (std::size_t i = 0; back && i < pulled.size(); ++i)
			{
				const int side = below(int(i), rig.arms[1].shoulder);
				const auto& arm = rig.arms[side];
				const bool moved = below(int(i), arm.shoulder) && !below(int(i), arm.wrist);
				const auto away = hands::scale(hands::unit(hands::sub(folded[arm.shoulder].position, folded[arm.elbow].position)), moved ? (side ? 6.f : 4.f) : 0.f);
				back = apart(pulled[i].position, hands::add(folded[i].position, away)) < .01f;
			}
			check(back, "a sleeve which cannot be trimmed only moves back along itself");
		}
		{
			// The camera branch as a second root.
			auto model = first_person_body();
			model.parents[std::size_t(model.find("tag_view"))] = -1;
			std::vector<bone> pose;
			bool same = run_solver(model, 0, pose);
			for (std::size_t i = 1; same && i < ordinary.names.size(); ++i)
				same = apart(reference[i].position, pose[std::size_t(model.find(ordinary.names[i]))].position) < .02f;
			check(same, "arms under a second root still belong to the chest");
		}
		{
			std::vector<bone> back;
			const auto chest = std::size_t(ordinary.find("j_spine4"));
			check(run_solver(ordinary, .1f, back) && std::abs(reference[chest].position[0] - back[chest].position[0] - 3.937f) < .05f,
				"a larger body offset moves the chest back from the eyes");
		}

		check(counterpart_score("h1_gfl_ump40_viewhands", "h1_gfl_ump40_viewbody") > counterpart_score("h1_gfl_ump40_viewhands", "h1_gfl_ump40_worldbody") &&
			counterpart_score("h1_gfl_ump40_viewhands", "h1_gfl_ump40_worldbody") > 0 &&
			counterpart_score("h2_gfl_m4a1_viewhands", "h2_gfl_m4a1_viewbody") > counterpart_score("h2_gfl_m4a1_viewhands", "h2_gfl_m4a1_body") &&
			counterpart_score("h2_gfl_m4a1_viewhands", "h2_gfl_m4a1_body") > 0, "mod hands select the body with their own name");
		check(!counterpart_score("h2_gfl_m4a1_viewhands", "h2_gfl_m4_sopmod_ii_viewbody") && !counterpart_score("h2_gfl_m4_sopmod_ii_viewhands", "h2_gfl_m4_sopmod_ii_viewbody_uaz") &&
			!counterpart_score("h2_gfl_m4a1_viewhands", "h2_gfl_m4a1_head") && !counterpart_score("viewhands_h1_sas_ct", "worldbody_h1_sas_ct") &&
			!counterpart_score("h2_gfl_m4a1_viewhands", "h2_gfl_m4a1_viewbody_player") &&
			counterpart_score("h2_gfl_m4a1_viewhands_player", "h2_gfl_m4a1_viewbody") > 0 && !counterpart_score("viewhands_player_usmc", "viewbody_usmc") &&
			!counterpart_score("", "viewbody") && !counterpart_score("viewhands", "viewbody"), "other characters and native hands have no counterpart");
		check(counterpart_head("h2_gfl_m4a1_viewhands", "h2_gfl_m4a1_head") && !counterpart_head("h2_gfl_m4a1_viewhands", "h2_gfl_suomi_head") &&
			!counterpart_head("viewhands_player_usmc", "head"), "mod hands select their own head");

		{
			using namespace scene_models::dobj_visibility;
			std::array<std::byte, 5 * stride> records{};
			std::array<std::uint8_t, 5> primary{1, 1, 1, 1, 1};
			int hand{}, body{}, soldier{};
			const auto put = [&](std::size_t i, std::uint32_t entity, const void* object)
			{
				const std::uint32_t packed = entity << 8 | 0x5a;
				std::memcpy(records.data() + i * stride + 0x90, &packed, 4);
				std::memcpy(records.data() + i * stride + 0x98, &object, sizeof(object));
			};
			put(0, 3999, &hand); put(1, 4012, &hand); put(2, 4013, &hand); put(3, 4005, &body); put(4, 7, &soldier);
			const auto select = [&](const void* object) { return object == &body; };
			hide_shadow_only(records, primary, 0, 6, select);
			check(primary == std::array<std::uint8_t, 5>{1, 1, 1, 1, 1}, "an invalid preparation range changes nothing");
			hide_shadow_only(records, primary, 0, 5, select);
			check(primary == std::array<std::uint8_t, 5>{1, 0, 0, 0, 1}, "only shadow copies and shadow bodies leave the eyes");
		}
		{
			using namespace vr::gameplay::lamp_shadow;
			std::array<std::byte, mwr::world_entity_shadow + sizeof(void*)> world{};
			const unsigned sun = 1, lights = 5;
			std::vector<std::uint32_t> table(table_words(3));
			auto* pointer = table.data();
			std::memcpy(world.data() + 52, &sun, 4); std::memcpy(world.data() + 56, &lights, 4); std::memcpy(world.data() + 1808, &pointer, sizeof(pointer));
			const auto fields = read_world(world);
			check(lamp_count(fields, 5) == 3u && !lamp_count(fields, 6) && !lamp_count({1, 5, nullptr}, 5) && !lamp_count({4, 5, pointer}, 5) &&
				!lamp_count({7, 5, pointer}, 5) && !lamp_count({0, 9999, pointer}, 9999), "lamp table requires a consistent world");
			std::array<std::byte, mwr::light_stride> light{};
			const std::array<float, 3> at{10, 20, 30}; const float radius = 100;
			std::memcpy(light.data() + 44, at.data(), 12); std::memcpy(light.data() + 80, &radius, 4);
			const auto l = read_lamp(light.data());
			check(reaches(l, {10, 20, 150}, 48) && !reaches(l, {10, 20, 200}, 48) && !reaches(l, {NAN, 0, 0}, 48), "lamp reach includes the object's size");
			table[0] = 0xffff0000;
			check(set(table, 4013, 2, 3, true) && linked(table, 4013, 3) && !linked(table, 4012, 3) && !linked(table, 4014, 3) && table[0] == 0xffff0000 &&
				(table[(4013u * 3 + 2) / 32] >> ((4013u * 3 + 2) % 32) & 1) && set(table, 4013, 2, 3, false) && !linked(table, 4013, 3) &&
				!set(table, 4032, 0, 3, true) && !set(table, 1, 3, 3, true), "lamp links change one bit inside the table");
		}
		{
			using vr::hand;
			vr::gameplay::weapons::hold foregrip{}; foregrip.weapon = 5; foregrip.support = hand::left;
			auto both = foregrip; both.rear = hand::right;
			check(foregrip.manipulation_hand() == hand::right && both.manipulation_hand() == hand::none,
				"a gun held by its foregrip alone leaves the other hand free");
		}
	}
}
