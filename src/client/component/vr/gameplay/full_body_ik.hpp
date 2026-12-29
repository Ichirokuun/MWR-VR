#pragma once

#include "hands/pose_solver.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

namespace vr::gameplay::full_body
{
	using hands::add;
	using hands::bone;
	using hands::conjugate;
	using hands::cross;
	using hands::dot;
	using hands::from_axis;
	using hands::from_to;
	using hands::length;
	using hands::multiply;
	using hands::normalize;
	using hands::quat;
	using hands::rotate;
	using hands::scale;
	using hands::sub;
	using hands::unit;
	using hands::vec;

	struct leg_bones
	{
		int hip{-1}, knee{-1}, ankle{-1}, ball{-1};
		float thigh_len{}, shin_len{}, ankle_height{};
	};

	struct arm_bones
	{
		int clavicle{-1}, shoulder{-1}, elbow{-1}, wrist{-1};
		float upper_len{}, lower_len{};
	};

	struct body_rig
	{
		bool valid{};
		const char* rejection{"not bound"};
		int count{};
		std::array<int, 256> parent{};
		std::array<int, 256> order{};      // Parents before children
		std::array<bone, 256> bind{};
		int mainroot{-1};
		int spinelower{-1};
		int spineupper{-1};
		int spine4{-1};                    // The highest spine bone if j_spine4 is absent
		bool has_spine4{};
		int neck{-1};
		int head{-1};
		std::array<leg_bones, 2> legs{};   // 0 = left, 1 = right
		std::array<arm_bones, 2> arms{};   // 0 = left, 1 = right
		float pelvis_height{37.f};
		float torso_height{17.f};
		float neck_height{57.f};
		float hip_half_width{4.5f};
		float shoulder_half_width{7.2f};
	};

	struct solver_input
	{
		vec head_position{};                  // World units
		vec head_forward{1.f, 0.f, 0.f};      // World unit vector
		vec head_up{0.f, 0.f, 1.f};           // World unit vector
		std::array<vec, 3> head_yaw_axis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
		float units_per_meter{39.3700787f};
		float ground_z{};                     // Player feet Z (ps->origin[2])
		vec velocity{};                       // World units/s (ps->velocity)
		bool ducked{};
		bool prone{};
		bool on_ground{true};
		bool airborne{};                      // Jumping or falling (no ground entity)
		bool mounted{};
		std::array<bool, 2> hands_valid{};
		std::array<vec, 2> hand_positions{};  // World-space left/right wrists
		std::array<bool, 2> vr_arm_valid{};   // Exact solved VR viewhands arm bones
		std::array<vec, 2> vr_arm_shoulder{};
		std::array<vec, 2> vr_arm_elbow{};
		std::array<vec, 2> vr_arm_wrist{};
		float height_scale{1.f};              // vr_playerHeight / 175
		float back_offset_meters{};           // vr_bodyBackOffset: chest further behind the eyes
		float dt{0.011f};
		std::uint64_t generation{};
	};

	struct solver_output
	{
		bool valid{};
		std::array<vec, 2> shoulders{};       // Solved world shoulder anchors for VR arms
		std::array<vec, 2> feet{};            // Solved world ankle positions (diagnostic)
		vec pelvis{};
		float scale{1.f};                     // Body size relative to the bind pose
		float body_yaw{};
		float crouch_blend{};
		float prone_blend{};
	};

	inline quat slerp(quat a, quat b, float t) noexcept
	{
		t = std::clamp(t, 0.f, 1.f);
		a = normalize(a);
		b = normalize(b);
		float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
		if (d < 0.f)
		{
			d = -d;
			for (float& x : b) x = -x;
		}
		if (d > 0.9995f)
		{
			quat r{};
			for (unsigned i = 0; i < 4; ++i) r[i] = a[i] + (b[i] - a[i]) * t;
			return normalize(r);
		}
		const float theta = std::acos(std::clamp(d, -1.f, 1.f));
		const float s = std::sin(theta);
		const float wa = std::sin((1.f - t) * theta) / s;
		const float wb = std::sin(t * theta) / s;
		quat r{};
		for (unsigned i = 0; i < 4; ++i) r[i] = wa * a[i] + wb * b[i];
		return normalize(r);
	}

	inline quat axis_angle(vec axis, float radians) noexcept
	{
		const float len = length(axis);
		if (len < 1e-5f || !std::isfinite(radians)) return {0.f, 0.f, 0.f, 1.f};
		const float half = 0.5f * radians;
		const float s = std::sin(half) / len;
		return normalize({axis[0] * s, axis[1] * s, axis[2] * s, std::cos(half)});
	}

	inline quat yaw_quat(float radians) noexcept
	{
		return {0.f, 0.f, std::sin(0.5f * radians), std::cos(0.5f * radians)};
	}

	inline float wrap_radians(float r) noexcept
	{
		constexpr float pi = 3.14159265358979323846f;
		constexpr float two_pi = 6.28318530717958647692f;
		r = std::fmod(r + pi, two_pi);
		if (r < 0.f) r += two_pi;
		return r - pi;
	}

	// 0..1 ease of x between a and b.
	inline float ease(float x, float a = 0.f, float b = 1.f) noexcept
	{
		const float u = std::clamp((x - a) / (b - a), 0.f, 1.f);
		return u * u * (3.f - 2.f * u);
	}

	// First-person bodies hang both arms from tag_view/tag_torso, beside the pelvis,
	// because scripts animate them with the camera. Join that branch to the chest,
	// and move such a model into the pose the solver expects: facing +x, standing
	// on z = 0. Models with ordinary arms are left alone.
	inline bool attach_loose_arms(body_rig& rig) noexcept
	{
		const auto below = [&](int i, int root)
		{
			for (; i >= 0; i = rig.parent[i]) if (i == root) return true;
			return false;
		};
		bool joined{};
		for (const auto& arm : rig.arms)
		{
			if (arm.shoulder < 0 || below(arm.shoulder, rig.mainroot)) continue;
			// No cycle is possible: the branch starts below the last ancestor it
			// shares with the chest.
			int branch = arm.shoulder;
			while (rig.parent[branch] >= 0 && !below(rig.spine4, rig.parent[branch])) branch = rig.parent[branch];
			rig.parent[branch] = rig.spine4;
			joined = true;
		}
		if (!joined) return true;

		std::array<bool, 256> placed{};
		for (int n = 0; n < rig.count;)
		{
			const int before = n;
			for (int i = 0; i < rig.count; ++i)
				if (!placed[i] && (rig.parent[i] < 0 || placed[rig.parent[i]])) { placed[i] = true; rig.order[n++] = i; }
			if (n == before) return false;
		}

		for (const auto& leg : rig.legs) if (leg.hip < 0 || leg.ankle < 0) return false;
		const auto at = [&](int i) { return rig.bind[i].position; };
		const vec left = sub(at(rig.legs[0].hip), at(rig.legs[1].hip));
		if (std::hypot(left[0], left[1]) < 1.f) return false;
		const quat turn = yaw_quat(-std::atan2(-left[0], left[1]));
		for (int i = 0; i < rig.count; ++i)
			rig.bind[i] = {normalize(multiply(turn, rig.bind[i].rotation)), rotate(turn, at(i)), rig.bind[i].weight};
		// The ankle joint is about four units above the floor.
		const vec hips = scale(add(at(rig.legs[0].hip), at(rig.legs[1].hip)), 0.5f);
		const vec origin{hips[0], hips[1], 0.5f * (at(rig.legs[0].ankle)[2] + at(rig.legs[1].ankle)[2]) - 4.f};
		for (int i = 0; i < rig.count; ++i) rig.bind[i].position = sub(at(i), origin);
		return true;
	}

	inline bool build_body_rig(std::span<const std::string_view> names,
		std::span<const int> parents, std::span<const bone> bind_bones, body_rig& out) noexcept
	{
		out = {};
		const auto reject = [&](const char* reason) { out.rejection = reason; return false; };
		if (names.empty() || names.size() > 255 || names.size() != parents.size() || names.size() != bind_bones.size())
			return reject("unsupported bone count");
		out.count = static_cast<int>(names.size());
		for (int i = 0; i < out.count; ++i)
		{
			if (parents[i] < -1 || parents[i] >= i) return reject("unsupported hierarchy");
			out.parent[i] = parents[i];
			out.bind[i] = bind_bones[i];
			out.bind[i].rotation = normalize(bind_bones[i].rotation);
			out.bind[i].weight = 2.f;
			for (float x : out.bind[i].position) if (!std::isfinite(x)) return reject("invalid bind pose");
		}
		const auto find = [&](std::string_view target) -> int
		{
			for (int i = 0; i < out.count; ++i)
				if (names[i] == target) return i;
			return -1;
		};
		out.mainroot = find("j_mainroot");
		out.spinelower = find("j_spinelower");
		out.spineupper = find("j_spineupper");
		out.spine4 = find("j_spine4");
		out.neck = find("j_neck");
		out.head = find("j_head");
		out.legs[0] = {find("j_hip_le"), find("j_knee_le"), find("j_ankle_le"), find("j_ball_le")};
		out.legs[1] = {find("j_hip_ri"), find("j_knee_ri"), find("j_ankle_ri"), find("j_ball_ri")};
		out.arms[0] = {find("j_clavicle_le"), find("j_shoulder_le"), find("j_elbow_le"), find("j_wrist_le")};
		out.arms[1] = {find("j_clavicle_ri"), find("j_shoulder_ri"), find("j_elbow_ri"), find("j_wrist_ri")};

		if (out.mainroot < 0) return reject("no pelvis (j_mainroot)");
		// First-person and imported bodies may have fewer spine bones: the highest
		// one carries the chest, and a missing lower one follows the next above it.
		out.has_spine4 = out.spine4 >= 0;
		if (!out.has_spine4) out.spine4 = out.spineupper >= 0 ? out.spineupper : out.spinelower >= 0 ? out.spinelower : out.mainroot;
		if (out.spineupper < 0) out.spineupper = out.spine4;
		if (out.spinelower < 0) out.spinelower = out.spineupper;
		for (int i = 0; i < out.count; ++i) out.order[i] = i;
		if (!attach_loose_arms(out)) return reject("arms cannot be joined to the chest");
		for (int s = 0; s < 2; ++s)
		{
			auto& leg = out.legs[s];
			if (leg.hip < 0 || leg.knee < 0 || leg.ankle < 0) return reject("missing leg bone");
			leg.thigh_len = length(sub(out.bind[leg.knee].position, out.bind[leg.hip].position));
			leg.shin_len = length(sub(out.bind[leg.ankle].position, out.bind[leg.knee].position));
			leg.ankle_height = std::clamp(out.bind[leg.ankle].position[2], 2.0f, 8.0f);
			if (leg.thigh_len < 6.f || leg.thigh_len > 35.f || leg.shin_len < 6.f || leg.shin_len > 35.f)
				return reject("unsupported leg length");

			auto& arm = out.arms[s];
			if (arm.shoulder < 0) return reject("missing shoulder bone");
			if (arm.elbow >= 0 && arm.wrist >= 0)
			{
				arm.upper_len = length(sub(out.bind[arm.elbow].position, out.bind[arm.shoulder].position));
				arm.lower_len = length(sub(out.bind[arm.wrist].position, out.bind[arm.elbow].position));
			}
		}

		out.pelvis_height = std::clamp(out.bind[out.mainroot].position[2], 24.f, 48.f);
		out.torso_height = std::clamp(out.bind[out.spine4].position[2] - out.bind[out.mainroot].position[2], 10.f, 28.f);
		out.neck_height = out.neck >= 0 ? std::clamp(out.bind[out.neck].position[2], 45.f, 70.f)
			: out.has_spine4 ? (out.pelvis_height + out.torso_height + 4.f)
			: std::clamp(0.5f * (out.bind[out.arms[0].shoulder].position[2] + out.bind[out.arms[1].shoulder].position[2]) + 3.f, 45.f, 70.f);
		out.hip_half_width = std::clamp(0.5f * length(sub(out.bind[out.legs[0].hip].position, out.bind[out.legs[1].hip].position)), 2.5f, 9.f);
		out.shoulder_half_width = std::clamp(0.5f * length(sub(out.bind[out.arms[0].shoulder].position, out.bind[out.arms[1].shoulder].position)), 4.5f, 11.f);
		out.valid = true;
		out.rejection = nullptr;
		return true;
	}

	// The VR hands draw their own arms. Where the body's own cannot be cut off, the
	// forearm turns back inside the upper arm and the hand (and a head) goes into the
	// chest: nobody sees two pairs of hands. A sleeve which could not be trimmed moves
	// back into the torso by `pull`, so it still ends where the VR arm's begins.
	inline void fold_arms(const body_rig& rig, float s, std::span<bone> pose, const std::array<float, 2>& pull = {}) noexcept
	{
		if (!rig.valid || static_cast<int>(pose.size()) < rig.count) return;
		const auto at = [&](int i) { return rig.bind[i].position; };
		const quat chest = normalize(multiply(pose[rig.spine4].rotation, conjugate(rig.bind[rig.spine4].rotation)));
		const vec origin = pose[rig.spine4].position;
		const vec shoulders = scale(add(at(rig.arms[0].shoulder), at(rig.arms[1].shoulder)), 0.5f);
		// Rigidly moves a bone with everything below it.
		const auto carry = [&](int root, quat turn, vec position)
		{
			const vec from = pose[root].position;
			for (int i = 0; i < rig.count; ++i)
			{
				int p = i;
				while (p >= 0 && p != root) p = rig.parent[p];
				if (p < 0) continue;
				pose[i].position = add(position, rotate(turn, sub(pose[i].position, from)));
				pose[i].rotation = normalize(multiply(turn, pose[i].rotation));
			}
		};
		// "Along" ends up pointing down.
		const auto fold = [&](int root, vec along, vec inside)
		{
			if (root < 0) return;
			const quat target = normalize(multiply(chest, multiply(from_to(unit(along), {0.f, 0.f, -1.f}), rig.bind[root].rotation)));
			carry(root, normalize(multiply(target, conjugate(pose[root].rotation))),
				add(origin, rotate(chest, scale(sub(inside, at(rig.spine4)), s))));
		};
		for (int side = 0; side < 2; ++side)
		{
			const auto& arm = rig.arms[side];
			const vec inside{shoulders[0], (side ? -0.5f : 0.5f) * rig.shoulder_half_width, shoulders[2] - 2.f};
			const vec down{0.f, 0.f, -1.f};
			if (arm.elbow < 0 || arm.wrist < 0) { fold(arm.shoulder, down, inside); continue; }
			const vec forearm = sub(at(arm.wrist), at(arm.elbow));
			const vec now = rotate(normalize(multiply(pose[arm.elbow].rotation, conjugate(rig.bind[arm.elbow].rotation))), forearm);
			const vec back = sub(pose[arm.shoulder].position, pose[arm.elbow].position);
			if (length(now) > 0.5f && length(back) > 0.5f)
				carry(arm.elbow, from_to(unit(now), unit(back)), pose[arm.elbow].position);
			if (length(back) > 0.5f)
				carry(arm.shoulder, {0.f, 0.f, 0.f, 1.f}, add(pose[arm.shoulder].position, scale(unit(back), pull[side])));
			fold(arm.wrist, forearm, inside);
		}
		fold(rig.head, {0.f, 0.f, -1.f}, sub(shoulders, {0.f, 0.f, 9.f}));
	}

	// Stateful full-body IK solver with procedural stepping, crouching, leaning,
	// prone alignment, and world-space foot pinning.
	class solver
	{
		struct foot_state
		{
			vec pos{};          // Current world ankle position (before heel lift)
			vec from{};         // Liftoff position of the running swing
			float yaw{}, from_yaw{};
			float u{};          // Swing progress 0..1
			bool swinging{};
		};

		bool initialized_{};
		std::uint64_t generation_{};
		float body_yaw_{};
		float crouch_blend_{};
		float prone_blend_{};
		vec last_root_xy_{};
		vec velocity_{};        // Smoothed horizontal speed of the body anchor
		float phase_{};         // Gait cycle 0..1, left foot lands at 0, right at .5
		float move_blend_{};
		bool walking_{};
		std::array<foot_state, 2> feet_{};
		int last_stepped_foot_{1};
		float air_time_{};
		float air_blend_{};
		float fall_speed_{};    // Fastest fall of the running jump
		float air_vz_{};        // Last airborne vertical speed, held while the pose fades out
		float land_time_{10.f};
		float land_strength_{};
		int lead_foot_{};       // Leg that goes first in the air
		float crawl_phase_{};
		float crawl_blend_{};

		static bool solve_two_bone(vec root, vec target, float len_a, float len_b, vec pole_dir,
			vec& out_mid, vec& out_end) noexcept
		{
			const vec diff = sub(target, root);
			const float dist = length(diff);
			const float min_reach = std::abs(len_a - len_b) + 0.1f;
			const float max_reach = (len_a + len_b) * 0.998f;
			const float reach = std::clamp(dist, min_reach, max_reach);
			const vec dir = dist > 1e-4f ? scale(diff, 1.f / dist) : vec{0.f, 0.f, -1.f};

			vec pole = sub(pole_dir, scale(dir, dot(pole_dir, dir)));
			if (length(pole) < 1e-4f)
			{
				const vec fallback = std::abs(dir[2]) < 0.9f ? vec{0.f, 0.f, 1.f} : vec{1.f, 0.f, 0.f};
				pole = sub(fallback, scale(dir, dot(fallback, dir)));
			}
			pole = unit(pole);

			const float along = (len_a * len_a - len_b * len_b + reach * reach) / (2.f * reach);
			const float perp_sq = std::max(0.f, len_a * len_a - along * along);
			out_mid = add(root, add(scale(dir, along), scale(pole, std::sqrt(perp_sq))));
			out_end = add(root, scale(dir, reach));
			return true;
		}

	public:
		void reset() noexcept { *this = {}; }

		bool solve(const body_rig& rig, const solver_input& in, std::span<bone> out_bones, solver_output& out) noexcept
		{
			out = {};
			if (!rig.valid || static_cast<int>(out_bones.size()) < rig.count) return false;
			for (float x : in.head_position) if (!std::isfinite(x)) return false;
			if (!std::isfinite(in.ground_z) || !std::isfinite(in.units_per_meter) || in.units_per_meter <= 1.f)
				return false;

			const float dt = std::clamp(std::isfinite(in.dt) ? in.dt : 0.011f, 0.001f, 0.05f);
			const float height_s = std::clamp(std::isfinite(in.height_scale) ? in.height_scale : 1.f, 0.82f, 1.18f);
			// MWR player standing eye height is 60 units, while NPC body_sp_* models
			// have authored eyes at ~neck_height+5 (~65.5 units). Fit the body scale
			// to MWR's eye height so standing legs stay straight and shoulders match VR.
			const float authored_eye_h = std::max(55.f, rig.neck_height + 5.f);
			const float s = (60.f / authored_eye_h) * height_s;
			const float head_yaw = std::atan2(in.head_yaw_axis[0][1], in.head_yaw_axis[0][0]);

			// Detect teleports, level loads, or tracking resets.
			const vec head_xy{in.head_position[0], in.head_position[1], 0.f};
			const float teleport_dist = initialized_ ? length(sub(head_xy, last_root_xy_)) : 9999.f;
			const bool reseed = !initialized_ || generation_ != in.generation || teleport_dist > 48.f;
			// Gait speed follows what is drawn (stick and room-scale walking alike).
			if (reseed)
			{
				velocity_ = {};
				walking_ = false;
				move_blend_ = 0.f;
				air_time_ = air_blend_ = air_vz_ = fall_speed_ = land_strength_ = crawl_blend_ = 0.f;
				land_time_ = 10.f;
			}
			else
			{
				const vec raw = scale(sub(head_xy, last_root_xy_), 1.f / dt);
				velocity_ = add(velocity_, scale(sub(raw, velocity_), 1.f - std::exp(-dt / 0.08f)));
			}
			const vec root_step = reseed ? vec{} : sub(head_xy, last_root_xy_);
			last_root_xy_ = head_xy;

			// 1. Body yaw: follows movement when walking, follows head with a gentle
			//    deadzone when standing still so quick glances don't spin the whole body.
			const float speed_xy = std::hypot(velocity_[0], velocity_[1]);
			if (reseed)
			{
				body_yaw_ = head_yaw;
			}
			else
			{
				float target_yaw = head_yaw;
				// If both hands are in front of the player (e.g. holding a rifle), bias
				// the torso slightly toward the hand centroid direction for tactical stance.
				if (in.hands_valid[0] && in.hands_valid[1] && !in.prone)
				{
					const vec mid_hand = scale(add(in.hand_positions[0], in.hand_positions[1]), 0.5f);
					const vec to_hands{mid_hand[0] - in.head_position[0], mid_hand[1] - in.head_position[1], 0.f};
					if (length(to_hands) > 5.f)
					{
						const float hand_yaw = std::atan2(to_hands[1], to_hands[0]);
						const float h_diff = wrap_radians(hand_yaw - head_yaw);
						if (std::abs(h_diff) < 1.1f) target_yaw = wrap_radians(head_yaw + h_diff * 0.35f);
					}
				}
				const float yaw_diff = wrap_radians(target_yaw - body_yaw_);
				const float deadzone = (speed_xy > 12.f || in.mounted) ? 0.08f : 0.35f; // ~20 deg idle deadzone
				if (std::abs(yaw_diff) > deadzone)
				{
					const float excess = yaw_diff - std::copysign(deadzone, yaw_diff);
					const float rate = speed_xy > 12.f ? 10.f : 6.f;
					body_yaw_ = wrap_radians(body_yaw_ + excess * (1.f - std::exp(-dt * rate)));
				}
				else if (speed_xy > 12.f)
				{
					body_yaw_ = wrap_radians(body_yaw_ + yaw_diff * (1.f - std::exp(-dt * 5.f)));
				}
			}

			const float cy = std::cos(body_yaw_), sy = std::sin(body_yaw_);
			const vec body_fwd{cy, sy, 0.f};
			const vec body_left{-sy, cy, 0.f};
			const vec world_up{0.f, 0.f, 1.f};

			// 2. Stance & posture ratios (combines native duck/prone + physical HMD height).
			const float nominal_eye_h = 60.f * height_s;
			const float eye_above_ground = std::clamp(in.head_position[2] - in.ground_z, 8.f, 84.f);
			const float height_ratio = std::clamp(eye_above_ground / nominal_eye_h, 0.15f, 1.15f);

			const float target_prone = (!in.mounted && (in.prone || eye_above_ground < 19.f)) ? 1.f : 0.f;
			const float phys_crouch = in.mounted ? 0.f : std::clamp((0.88f - height_ratio) / 0.35f, 0.f, 1.f);
			const float target_crouch = target_prone > 0.5f ? 0.f : std::max((!in.mounted && in.ducked) ? 0.85f : 0.f, phys_crouch);

			if (reseed)
			{
				crouch_blend_ = target_crouch;
				prone_blend_ = target_prone;
			}
			else
			{
				const float k = 1.f - std::exp(-dt * 12.f);
				crouch_blend_ += (target_crouch - crouch_blend_) * k;
				// Going prone is a staged motion (knees, then chest), so it runs at a fixed pace.
				prone_blend_ = target_prone > prone_blend_ ? std::min(target_prone, prone_blend_ + dt / 0.6f)
					: std::max(target_prone, prone_blend_ - dt / 0.5f);
			}
			const float prone = ease(prone_blend_);

			// Jump: push off, tuck, reach for the ground, absorb the landing.
			const bool airborne = in.airborne && !in.mounted && prone < 0.3f;
			const float vz = in.velocity[2];
			if (airborne)
			{
				if (air_time_ <= 0.f)
					lead_foot_ = dot(sub(feet_[1].pos, feet_[0].pos), body_fwd) > 2.f ? 1 : 0;
				air_time_ += dt;
				fall_speed_ = std::max(fall_speed_, -vz);
			}
			else
			{
				if (air_time_ > 0.15f)
				{
					land_strength_ = std::clamp((fall_speed_ - 60.f) / 220.f, 0.f, 1.f);
					land_time_ = 0.f;
				}
				air_time_ = fall_speed_ = 0.f;
			}
			// Steps and curbs leave the ground briefly; only a jump or a real fall counts.
			const float air_target = airborne && (vz > 80.f || air_time_ > 0.12f || air_blend_ > 0.5f) ? 1.f : 0.f;
			air_blend_ += (air_target - air_blend_) * (1.f - std::exp(-dt * (air_target > air_blend_ ? 14.f : 22.f)));
			if (airborne) air_vz_ = vz;
			const float rising = std::clamp(air_vz_ / 180.f, 0.f, 1.f);
			const float falling = std::clamp(-air_vz_ / 180.f, 0.f, 1.f);
			const float apex = 1.f - rising - falling;
			land_time_ = std::min(land_time_ + dt, 10.f);
			const float land = land_strength_ * (land_time_ < 0.08f ? ease(land_time_, 0.f, 0.08f)
				: std::exp(-(land_time_ - 0.08f) / 0.13f));

			// Gait timing. Stride and stance share grow from walk to run; the cycle
			// advances with distance, so a planted foot stays put on the ground.
			const bool grounded = in.on_ground && !in.mounted && prone < 0.3f;
			const bool was_walking = walking_;
			walking_ = grounded && speed_xy > (walking_ ? 12.f : 20.f);
			move_blend_ += ((walking_ ? 1.f : 0.f) - move_blend_) * (1.f - std::exp(-dt * 8.f));
			const float run = std::clamp((speed_xy - 80.f) / 100.f, 0.f, 1.f);
			const vec move_dir = speed_xy > 1.f ? scale(velocity_, 1.f / speed_xy) : body_fwd;
			const float strafe = std::abs(dot(move_dir, body_left));
			const float walk_stride = std::clamp(24.f + 0.5f * speed_xy, 30.f, 56.f);
			const float stride = (walk_stride + (98.f - walk_stride) * run) *
				(1.f - 0.3f * crouch_blend_) * (1.f - 0.3f * strafe) * s;
			const float duty = 0.60f - 0.24f * run;
			const float cadence = std::min(speed_xy / stride, 2.3f); // cycles per second
			const float stance_travel = cadence > 0.f ? duty * speed_xy / cadence : 0.f;
			// Prone crawl: the legs take turns drawing a knee out to the side.
			const bool crawling = prone > 0.8f && !in.mounted && speed_xy > (crawl_blend_ > 0.5f ? 4.f : 8.f);
			crawl_blend_ += ((crawling ? 1.f : 0.f) - crawl_blend_) * (1.f - std::exp(-dt * 6.f));
			if (crawling)
			{
				const float way = dot(move_dir, body_fwd) < -0.3f ? -1.f : 1.f;
				crawl_phase_ = std::fmod(crawl_phase_ + way * std::min(speed_xy / 34.f, 1.4f) * dt + 1.f, 1.f);
			}
			const float crawl_wave = crawl_blend_ * std::sin(6.28318530718f * crawl_phase_);
			const vec side_offset = scale(body_left, (rig.hip_half_width + 0.6f + 1.2f * crouch_blend_) * s);
			if (walking_ && !was_walking)
			{
				// Lift the rear foot first.
				const float lead = dot(sub(sub(feet_[0].pos, feet_[1].pos), scale(side_offset, 2.f)), move_dir);
				phase_ = lead < 0.f ? duty : std::fmod(duty + 0.5f, 1.f);
			}
			else if (walking_)
			{
				phase_ = std::fmod(phase_ + cadence * dt, 1.f);
			}

			// 3. Upper-chest (j_spine4) and pelvis (j_mainroot) placement.
			// In MWR body_sp_* bind space, j_spine4 sits ~13.8" below the eyes and
			// ~6" behind the front of the face/vest pouches. Using the model's exact
			// vertical drop + back clearance keeps the chest/collar out of the camera
			// even when looking straight down or crouching.
			const float look_down = std::clamp(-in.head_forward[2], 0.f, 1.f);
			const float bind_eye_to_spine4 = std::clamp(authored_eye_h - rig.bind[rig.spine4].position[2], 10.f,
				rig.has_spine4 ? 18.f : 40.f);
			const float spine4_down = (bind_eye_to_spine4 + 0.6f * look_down) * s;
			// Lying down the neck points forward, so the chest has to sit further behind the eyes.
			const float extra_back = std::isfinite(in.back_offset_meters)
				? std::clamp(in.back_offset_meters, -0.1f, 0.3f) * in.units_per_meter : 0.f;
			const float spine4_back = (6.8f + 0.8f * look_down + 3.2f * crouch_blend_ + 11.0f * prone) * s + extra_back;

			vec spine4_pos = add(in.head_position,
				add(scale(body_fwd, -spine4_back), scale(world_up, -spine4_down)));
			// Prevent torso from sinking below the floor in prone/extreme crouch.
			const float min_spine4_z = in.ground_z + 7.5f * s;
			if (spine4_pos[2] < min_spine4_z) spine4_pos[2] = min_spine4_z;

			// Compute spine forward pitch (leans forward on crouch, lies flat on prone).
			const float head_pitch = std::asin(std::clamp(-in.head_forward[2], -0.99f, 0.99f));
			const float stand_lean = std::clamp(head_pitch * 0.10f, -0.05f, 0.14f);
			const float crouch_lean = 0.26f * crouch_blend_; // ~15 deg forward crouch lean
			const float prone_pitch = 1.32f * ease(prone_blend_, 0.15f, 1.f);  // ~76 deg lying flat along ground
			// Keep running lean very subtle so the hips and vest never swing behind the player at sprint speed.
			const float move_lean = (0.015f + 0.03f * run) * move_blend_ * std::clamp(dot(move_dir, body_fwd), -0.5f, 1.f);
			const float total_torso_pitch = (stand_lean + crouch_lean + move_lean) * (1.f - prone) + prone_pitch +
				air_blend_ * (0.10f * rising + 0.05f * apex + 0.13f * falling) + 0.22f * land;

			// Slight head-twist follow on upper chest vs pelvis.
			const float head_twist = std::clamp(wrap_radians(head_yaw - body_yaw_), -0.75f, 0.75f);
			const quat q_body_yaw = yaw_quat(body_yaw_);
			// Pitch about body_left (+pitch leans torso forward: +Z tilts toward +X).
			const quat q_pelvis_pitch = axis_angle(body_left, total_torso_pitch * (0.45f + 0.50f * prone));
			const quat q_chest_pitch = axis_angle(body_left, total_torso_pitch);
			const quat q_chest_twist = yaw_quat(head_twist * 0.35f);

			// The hip of the leading foot swings forward with it.
			const float hip_twist = -0.10f * move_blend_ * std::cos(6.28318530718f * phase_) *
				std::clamp(dot(move_dir, body_fwd), -1.f, 1.f) - 0.16f * crawl_wave;
			// Crawling lifts the hip on the side of the drawn knee.
			const quat pelvis_delta = normalize(multiply(axis_angle(body_fwd, 0.12f * crawl_wave),
				multiply(q_pelvis_pitch, yaw_quat(body_yaw_ + hip_twist))));
			const quat chest_delta = normalize(multiply(q_chest_twist, multiply(q_chest_pitch, q_body_yaw)));

			// Compute pelvis position backward along the bent spine from spine4_pos.
			const vec bind_spine_vec = scale(sub(rig.bind[rig.spine4].position, rig.bind[rig.mainroot].position), s);
			const quat mid_spine_delta = slerp(pelvis_delta, chest_delta, 0.5f);
			vec pelvis_pos = sub(spine4_pos, rotate(mid_spine_delta, bind_spine_vec));
			const float min_pelvis_z = in.ground_z + (16.f - 9.5f * ease(prone_blend_, 0.45f, 1.f)) * s; // hips stay up while kneeling
			if (pelvis_pos[2] < min_pelvis_z)
			{
				const float lift = min_pelvis_z - pelvis_pos[2];
				pelvis_pos[2] += lift;
				spine4_pos[2] += lift * 0.35f;
			}
			// Clamp max pelvis height to natural leg stretch so feet stay grounded when standing.
			const float full_leg_len = (rig.legs[0].thigh_len + rig.legs[0].shin_len) * s;
			const float hip_drop = std::max(0.f, (rig.bind[rig.mainroot].position[2] - rig.bind[rig.legs[0].hip].position[2]) * s);
			const float ankle_base_z = in.ground_z + rig.legs[0].ankle_height * s;
			const float max_pelvis_z = ankle_base_z + full_leg_len * 0.99f + hip_drop;
			// When standing upright, keep the pelvis near full standing leg extension so
			// the knees stay naturally straight instead of bowing forward under the chin.
			// ground_z follows the player's feet, so the same limits hold in the air.
			const bool free_legs = in.on_ground || in.airborne;
			if (free_legs && crouch_blend_ < 0.08f && prone < 0.08f)
			{
				const float stand_target_pelvis_z = ankle_base_z + full_leg_len * 0.985f + hip_drop;
				if (pelvis_pos[2] < stand_target_pelvis_z)
				{
					const float lift = std::min(stand_target_pelvis_z - pelvis_pos[2], 4.5f * s);
					pelvis_pos[2] += lift;
				}
			}
			if (free_legs && pelvis_pos[2] > max_pelvis_z)
			{
				const float drop = pelvis_pos[2] - max_pelvis_z;
				pelvis_pos[2] -= drop;
				spine4_pos[2] -= drop;
			}

			// Subtle knee-flex drop for the running stride; keep the drop small so the
			// upper chest stays anchored to the head and chest equipment instead of sinking away.
			const float bob = (0.35f + 0.25f * run) * (1.f - 2.f * run) *
				std::cos(12.56637061436f * (phase_ - 0.5f * duty));
			const float gait_drop = (0.9f + 0.6f * run) * (1.f - 0.6f * crouch_blend_) - bob;
			// The landing bends the knees the same way the stride does.
			const float wanted_drop = (in.on_ground ? gait_drop * move_blend_ : 0.f) + 6.5f * land * (1.f - prone);
			const float applied_gait_drop = wanted_drop > 0.001f
				? std::max(0.f, pelvis_pos[2] - std::max(min_pelvis_z, pelvis_pos[2] - wanted_drop * s))
				: 0.f;
			pelvis_pos[2] -= applied_gait_drop;
			pelvis_pos = add(pelvis_pos, scale(body_left, 1.3f * crawl_wave * s));

			// 4. Populate bone delta-rotations & world transforms hierarchically.
			//    Store per-bone delta rotation relative to bind pose so EVERY auxiliary
			//    bone (pouches, holsters, straps, kneepads) follows its parent cleanly.
			std::array<quat, 256> bone_delta{};
			std::array<bool, 256> solved_flag{};
			for (int i = 0; i < rig.count; ++i)
			{
				bone_delta[i] = pelvis_delta;
				out_bones[i].weight = 2.f;
			}

			// Set spine chain deltas cleanly.
			bone_delta[rig.mainroot] = pelvis_delta;
			bone_delta[rig.spinelower] = slerp(pelvis_delta, chest_delta, 0.30f);
			bone_delta[rig.spineupper] = slerp(pelvis_delta, chest_delta, 0.68f);
			bone_delta[rig.spine4] = chest_delta;
			bone_delta[rig.mainroot] = pelvis_delta; // Even if it stands in for the chest.
			if (rig.neck >= 0)
			{
				const quat neck_twist = yaw_quat(head_twist * 0.65f);
				bone_delta[rig.neck] = normalize(multiply(neck_twist, multiply(q_chest_pitch, q_body_yaw)));
			}

			// Place root / ancestors of mainroot (usually tag_origin = bone 0, mainroot = child).
			auto place_from_parent = [&](int idx)
			{
				const int p = rig.parent[idx];
				if (p < 0)
				{
					const vec root_offset = scale(sub(rig.bind[idx].position, rig.bind[rig.mainroot].position), s);
					out_bones[idx].position = add(pelvis_pos, rotate(pelvis_delta, root_offset));
					out_bones[idx].rotation = normalize(multiply(pelvis_delta, rig.bind[idx].rotation));
					bone_delta[idx] = pelvis_delta;
				}
				else
				{
					const vec local_off = scale(sub(rig.bind[idx].position, rig.bind[p].position), s);
					out_bones[idx].position = add(out_bones[p].position, rotate(bone_delta[p], local_off));
					// Inherit parent delta unless this bone already received a custom spine delta.
					const bool is_spine = (idx == rig.mainroot || idx == rig.spinelower ||
						idx == rig.spineupper || idx == rig.spine4 || idx == rig.neck);
					if (!is_spine) bone_delta[idx] = bone_delta[p];
					out_bones[idx].rotation = normalize(multiply(bone_delta[idx], rig.bind[idx].rotation));
				}
				solved_flag[idx] = true;
			};

			// First pass: solve everything hierarchically from pelvis up & out.
			for (int n = 0; n < rig.count; ++n) place_from_parent(rig.order[n]);

			// Re-anchor spine chain so j_mainroot sits at exact pelvis_pos, then lift the
			// upper torso back by applied_gait_drop so running leg flex never drags the chest/vest
			// down and away from the head or chest equipment.
			const vec root_err = sub(pelvis_pos, out_bones[rig.mainroot].position);
			for (int i = 0; i < rig.count; ++i) out_bones[i].position = add(out_bones[i].position, root_err);
			if (applied_gait_drop > 0.001f)
			{
				const auto is_upper_torso = [&](int idx) -> bool
				{
					for (int cur = idx; cur >= 0; cur = rig.parent[cur])
					{
						if (cur == rig.mainroot) return false;
						if (cur == rig.spinelower || cur == rig.spineupper || cur == rig.spine4) return true;
					}
					return false;
				};
				for (int i = 0; i < rig.count; ++i)
				{
					if (!is_upper_torso(i)) continue;
					const float w = i == rig.spine4 ? 1.0f : (i == rig.spinelower) ? 0.35f : (i == rig.spineupper ? 0.70f : 1.0f);
					out_bones[i].position[2] += applied_gait_drop * w;
				}
			}

			// 5. Clavicle, Exact VR Shoulder Welding & Arm IK (j_shoulder -> j_elbow -> j_wrist).
			//    When VR viewhands published exact solved arm bones, weld j_shoulder directly
			//    onto viewhands' shoulder (0.0mm seam error) and match the exact upper/lower arm
			//    vectors so the deltoid shoulder cap wraps coaxially around viewhands' sleeve and
			//    the shadow caster arms match the player's actual VR hands/weapon pose.
			const float vr_sh_half_w = 0.18f * height_s * in.units_per_meter;
			const float vr_sh_down = 0.20f * in.units_per_meter;
			const float vr_sh_back = 0.08f * in.units_per_meter;
			const auto orient_arm_seg = [](vec bind_dir, vec solved_dir, vec old_hinge, vec new_hinge) noexcept -> quat
			{
				const vec bd = unit(bind_dir), sd = unit(solved_dir);
				vec on = sub(old_hinge, scale(bd, dot(old_hinge, bd)));
				on = length(on) > 1e-4f ? unit(on) : vec{0.f, 0.f, 1.f};
				vec nn = sub(new_hinge, scale(sd, dot(new_hinge, sd)));
				nn = length(nn) > 1e-4f ? unit(nn) : on;
				return normalize(multiply(hands::arm_segment_frame(sd, nn), conjugate(hands::arm_segment_frame(bd, on))));
			};
			for (int side = 0; side < 2; ++side)
			{
				const auto& arm = rig.arms[side];
				const float sign = side == 0 ? 1.f : -1.f;
				const vec torso_sh = out_bones[arm.shoulder].position;
				vec sh_pos = torso_sh;

				const bool has_exact_vr = in.vr_arm_valid[side] &&
					length(sub(in.vr_arm_elbow[side], in.vr_arm_shoulder[side])) > 2.f &&
					length(sub(in.vr_arm_wrist[side], in.vr_arm_elbow[side])) > 2.f;

				if (has_exact_vr)
				{
					const vec gap = sub(in.vr_arm_shoulder[side], torso_sh);
					const float gap_len = length(gap);
					const float max_pull = (in.prone ? 5.0f : 11.5f) * s;
					const vec shift = (gap_len > max_pull && gap_len > 1e-4f)
						? scale(gap, max_pull / gap_len)
						: gap;
					sh_pos = add(torso_sh, shift);
					out_bones[arm.shoulder].position = sh_pos;
					if (arm.clavicle >= 0)
					{
						// Carry j_clavicle 85% of the shoulder shift so clavicle/shoulder blended
						// deltoid cloth stays tightly nested inside viewhands' open sleeve rim.
						const vec clav_pos = add(out_bones[arm.clavicle].position, scale(shift, 0.85f));
						out_bones[arm.clavicle].position = clav_pos;
						const vec bind_c2s = rotate(bone_delta[arm.clavicle],
							sub(rig.bind[arm.shoulder].position, rig.bind[arm.clavicle].position));
						const vec cur_c2s = sub(sh_pos, clav_pos);
						if (length(bind_c2s) > 0.5f && length(cur_c2s) > 0.5f)
						{
							const quat clav_aim = slerp({0.f, 0.f, 0.f, 1.f},
								from_to(unit(bind_c2s), unit(cur_c2s)), 0.85f);
							bone_delta[arm.clavicle] = normalize(multiply(clav_aim, bone_delta[arm.clavicle]));
							out_bones[arm.clavicle].rotation = normalize(multiply(bone_delta[arm.clavicle], rig.bind[arm.clavicle].rotation));
						}
					}
				}
				else
				{
					const vec vr_sh = add(in.head_position,
						add(scale(body_fwd, -vr_sh_back),
							add(scale(world_up, -vr_sh_down), scale(body_left, sign * vr_sh_half_w))));
					if (!in.prone)
					{
						const vec gap = sub(vr_sh, torso_sh);
						const float gap_len = length(gap);
						const float max_pull = 5.5f * s;
						const float pull = std::min(gap_len * 0.85f, max_pull);
						if (gap_len > 0.1f && pull > 0.05f)
						{
							const vec shift = scale(gap, pull / gap_len);
							if (arm.clavicle >= 0)
								out_bones[arm.clavicle].position = add(out_bones[arm.clavicle].position, scale(shift, 0.50f));
							sh_pos = add(torso_sh, shift);
							out_bones[arm.shoulder].position = sh_pos;
						}
					}
					if (arm.clavicle >= 0 && in.hands_valid[side])
					{
						const vec clav_pos = out_bones[arm.clavicle].position;
						const vec bind_clav_to_sh = sub(sh_pos, clav_pos);
						const vec to_hand = sub(in.hand_positions[side], clav_pos);
						if (length(bind_clav_to_sh) > 0.5f && length(to_hand) > 2.f)
						{
							const quat full_swing = from_to(unit(bind_clav_to_sh), unit(to_hand));
							const quat subtle = slerp({0.f, 0.f, 0.f, 1.f}, full_swing, 0.16f);
							bone_delta[arm.clavicle] = normalize(multiply(subtle, bone_delta[arm.clavicle]));
							out_bones[arm.clavicle].rotation = normalize(multiply(bone_delta[arm.clavicle], rig.bind[arm.clavicle].rotation));
						}
					}
				}

				if (arm.elbow >= 0 && arm.wrist >= 0 && arm.upper_len > 2.f && arm.lower_len > 2.f)
				{
					vec elbow_pos{}, wrist_pos{};
					const vec elbow_pole = unit(add(scale(body_left, sign * 0.65f),
						add(scale(world_up, -0.70f), scale(body_fwd, -0.35f))));
					if (has_exact_vr)
					{
						const vec raw_upper = sub(in.vr_arm_elbow[side], in.vr_arm_shoulder[side]);
						const vec raw_lower = sub(in.vr_arm_wrist[side], in.vr_arm_elbow[side]);
						const float u_len = std::clamp(length(raw_upper), 4.f * s, 22.f * s);
						const float l_len = std::clamp(length(raw_lower), 4.f * s, 22.f * s);
						elbow_pos = add(sh_pos, scale(unit(raw_upper), u_len));
						wrist_pos = add(elbow_pos, scale(unit(raw_lower), l_len));
					}
					else
					{
						const float upper_len = arm.upper_len * s;
						const float lower_len = arm.lower_len * s;
						const vec hand_target = in.hands_valid[side]
							? in.hand_positions[side]
							: add(sh_pos, add(scale(body_fwd, 4.f * s), add(scale(body_left, sign * 2.5f * s), scale(world_up, -(upper_len + lower_len) * 0.85f))));
						solve_two_bone(sh_pos, hand_target, upper_len, lower_len, elbow_pole, elbow_pos, wrist_pos);
					}

					const vec bind_upper = sub(rig.bind[arm.elbow].position, rig.bind[arm.shoulder].position);
					const vec bind_lower = sub(rig.bind[arm.wrist].position, rig.bind[arm.elbow].position);
					const vec solved_upper = sub(elbow_pos, sh_pos);
					const vec solved_lower = sub(wrist_pos, elbow_pos);

					vec solved_hinge = cross(unit(solved_upper), unit(solved_lower));
					if (length(solved_hinge) < 1e-3f)
					{
						const vec pole_fallback = has_exact_vr
							? hands::elbow_pole(unit(add(solved_upper, solved_lower)), in.head_yaw_axis, side)
							: elbow_pole;
						solved_hinge = unit(cross(unit(solved_upper), pole_fallback));
					}
					// Match anatomical bind bend axis: left (+Y -> +X) has -Z cross, right (-Y -> +X) has +Z cross.
					const vec bind_hinge{0.f, 0.f, -sign};
					const quat upper_rot = orient_arm_seg(bind_upper, solved_upper, bind_hinge, solved_hinge);
					const quat lower_rot = orient_arm_seg(bind_lower, solved_lower, bind_hinge, solved_hinge);

					bone_delta[arm.shoulder] = upper_rot;
					out_bones[arm.shoulder].position = sh_pos;
					out_bones[arm.shoulder].rotation = normalize(multiply(upper_rot, rig.bind[arm.shoulder].rotation));

					bone_delta[arm.elbow] = lower_rot;
					out_bones[arm.elbow].position = elbow_pos;
					out_bones[arm.elbow].rotation = normalize(multiply(lower_rot, rig.bind[arm.elbow].rotation));

					bone_delta[arm.wrist] = lower_rot;
					out_bones[arm.wrist].position = wrist_pos;
					out_bones[arm.wrist].rotation = normalize(multiply(lower_rot, rig.bind[arm.wrist].rotation));
				}
				out.shoulders[side] = out_bones[arm.shoulder].position;
			}

			// 6. Foot gait: planted feet are pinned in world space, the swinging foot
			//    arcs to where the body will be when it lands.
			std::array<vec, 2> foot_targets{};
			std::array<float, 2> foot_yaws{};
			std::array<float, 2> foot_pitches{};
			std::array<vec, 2> knee_poles{};
			const float leg_reach = full_leg_len;

			for (int side = 0; side < 2; ++side)
			{
				const float sign = side == 0 ? 1.f : -1.f;
				const float ankle_z = in.ground_z + rig.legs[side].ankle_height * s;
				// Staggered combat stance when crouching still (left forward, right back).
				const float stagger = sign * 5.5f * crouch_blend_ * (1.f - move_blend_) * s;
				// Going prone: the right knee drops first, then both legs stretch out behind.
				const float down = ease(prone_blend_ * 1.15f - 0.15f * (side == 0 ? 1.f : 0.f));
				const float kneel = rig.legs[side].shin_len * s * ease(down, 0.f, 0.5f);
				const float stretch = ease(down, 0.45f, 1.f);
				const float prone_back = kneel + (leg_reach * 0.96f - kneel) * stretch;
				const float draw = crawl_blend_ * std::pow(std::max(0.f,
					sign * std::sin(6.28318530718f * crawl_phase_)), 2.f);
				vec ideal = add({pelvis_pos[0], pelvis_pos[1], 0.f},
					add(scale(side_offset, sign), scale(body_fwd, stagger - prone_back + draw * leg_reach * 0.45f)));
				ideal = add(ideal, scale(body_left, sign * (3.f * stretch + 7.f * draw) * s));
				ideal[2] = ankle_z;

				// Knees: forward when upright, onto the floor while kneeling, out to the side when lying.
				const vec upright_pole = unit(add(body_fwd, scale(body_left, sign * (0.22f + 0.16f * crouch_blend_))));
				const vec kneel_pole = unit(add(body_fwd, add(scale(body_left, sign * 0.15f), scale(world_up, -0.8f))));
				const vec lying_pole = unit(add(scale(body_left, sign * 0.8f), scale(world_up, -0.45f)));
				const vec drawn_pole = unit(add(scale(body_left, sign), add(scale(body_fwd, 0.3f), scale(world_up, -0.1f))));
				vec knee_pole = add(upright_pole, scale(sub(kneel_pole, upright_pole), ease(down, 0.f, 0.35f)));
				knee_pole = add(knee_pole, scale(sub(lying_pole, knee_pole), stretch));
				knee_pole = add(knee_pole, scale(sub(drawn_pole, knee_pole), draw));
				knee_poles[side] = unit(knee_pole);

				auto& f = feet_[side];
				float lift = 0.f, pitch = 0.f;
				if (reseed || prone_blend_ > 0.02f || airborne || !in.on_ground)
				{
					// Not pinned: the feet travel with the body and ease into the pose.
					if (reseed) f.pos = ideal;
					else
					{
						f.pos = add(f.pos, root_step);
						f.pos = add(f.pos, scale(sub(ideal, f.pos), 1.f - std::exp(-dt * 14.f)));
						f.pos[2] = ideal[2];
					}
					// Ladder and similar: legs hang tucked.
					if (!in.on_ground && !airborne) f.pos[2] = std::max(ankle_z, pelvis_pos[2] - leg_reach * 0.78f);
					f.from = f.pos;
					f.yaw = f.from_yaw = body_yaw_;
					f.u = 0.f;
					f.swinging = false;
				}
				else
				{
					const float p = std::fmod(phase_ + 0.5f * side, 1.f);
					const float phase_u = (p - duty) / (1.f - duty);
					if (walking_)
					{
						if (p < duty) f.swinging = false;
						else if (!f.swinging && phase_u < 0.5f)
						{
							f.swinging = true;
							f.from = f.pos;
							f.from_yaw = f.yaw;
							f.u = 0.f;
						}
						if (f.swinging) f.u = std::max(f.u, phase_u);
					}
					else
					{
						// Standing: finish the current step, then correct one foot at a time.
						const float error = std::hypot(ideal[0] - f.pos[0], ideal[1] - f.pos[1]);
						const bool turned = std::abs(wrap_radians(body_yaw_ - f.yaw)) > 0.6f;
						if (!f.swinging && !feet_[1 - side].swinging && (error > 7.f * s || turned) &&
							(last_stepped_foot_ != side || error > 14.f * s))
						{
							f.swinging = true;
							f.from = f.pos;
							f.from_yaw = f.yaw;
							f.u = 0.f;
							last_stepped_foot_ = side;
						}
						if (f.swinging) f.u += dt / 0.24f;
					}

					if (f.swinging)
					{
						vec landing = ideal;
						if (walking_)
						{
							const float time_left = (1.f - std::min(f.u, 1.f)) * (1.f - duty) / std::max(cadence, 0.3f);
							landing = add(ideal, add(scale(velocity_, time_left), scale(move_dir, 0.48f * stance_travel)));
						}
						const float t = std::clamp(f.u, 0.f, 1.f);
						const float smooth = t * t * (3.f - 2.f * t);
						f.pos = add(f.from, scale(sub(landing, f.from), smooth));
						f.pos[2] = ankle_z;
						f.yaw = wrap_radians(f.from_yaw + wrap_radians(body_yaw_ - f.from_yaw) * smooth);
						const float height = walking_ ? (3.8f + 7.0f * run) * (1.f - 0.5f * crouch_blend_) : 2.8f;
						lift = std::sin(3.14159265359f * std::pow(t, 0.8f)) * height * s;
						// Toes trail after push-off and tip up just before the heel lands.
						pitch = walking_ ? (0.55f + 0.35f * run) * (1.f - t) * (1.f - t) -
							0.30f * t * std::sin(3.14159265359f * t) : 0.f;
						if (walking_) lift += 3.0f * s * (1.f - t) * (1.f - t); // carry the heel lift off the ground
						if (t >= 1.f) f.swinging = false;
					}
					else
					{
						f.pos[2] = ankle_z;
						if (walking_)
						{
							// Heel rises as the body passes over and leaves the foot behind.
							const float behind = dot(sub(ideal, f.pos), move_dir);
							const float heel = std::clamp((behind - 0.15f * stance_travel) /
								std::max(1.f, 0.35f * stance_travel), 0.f, 1.f);
							lift = 3.0f * s * heel;
							pitch = (0.55f + 0.35f * run) * heel;
						}
						// A sharp turn must not leave the leg overstretched.
						const vec off = sub(f.pos, ideal);
						const float spread = std::hypot(off[0], off[1]);
						const float limit = (walking_ ? 0.75f : 0.9f) * leg_reach;
						if (spread > limit)
						{
							f.pos[0] = ideal[0] + off[0] * limit / spread;
							f.pos[1] = ideal[1] + off[1] * limit / spread;
						}
					}
				}

				foot_targets[side] = {f.pos[0], f.pos[1], f.pos[2] + lift};
				foot_yaws[side] = f.yaw + sign * 0.08f; // toes slightly out
				foot_pitches[side] = pitch + (1.25f - pitch) * stretch - 0.35f * draw;
				foot_yaws[side] += sign * (0.25f * stretch + 0.6f * draw);

				if (air_blend_ > 0.001f)
				{
					// Rising: the lead knee drives up and the other leg trails. Apex: both
					// tucked. Falling: both reach down and slightly ahead to land.
					const bool lead = side == lead_foot_;
					const float up = (lead ? 11.f * rising + 15.f * apex + 3.f * falling
						: 3.f * rising + 11.f * apex + 2.f * falling) * s;
					const float ahead = (lead ? 7.f * rising + 8.f * apex + 6.f * falling
						: -9.f * rising - 4.f * apex + 1.f * falling) * s;
					const float toe = lead ? 0.35f * rising + 0.25f * apex - 0.2f * falling
						: 0.9f * rising + 0.65f * apex - 0.05f * falling;
					vec air = add({pelvis_pos[0], pelvis_pos[1], 0.f},
						add(scale(side_offset, sign), scale(body_fwd, ahead)));
					air[2] = ankle_z + up;
					foot_targets[side] = add(foot_targets[side], scale(sub(air, foot_targets[side]), air_blend_));
					foot_pitches[side] += (toe - foot_pitches[side]) * air_blend_;
				}
			}

			// 7. Analytical 2-Bone Leg IK (j_hip -> j_knee -> j_ankle -> j_ball).
			for (int side = 0; side < 2; ++side)
			{
				const auto& leg = rig.legs[side];
				const float sign = side == 0 ? 1.f : -1.f;
				const vec hip_pos = out_bones[leg.hip].position;
				const float thigh_len = leg.thigh_len * s;
				const float shin_len = leg.shin_len * s;

				vec knee_pole = knee_poles[side];

				vec knee_pos{}, ankle_pos{};
				solve_two_bone(hip_pos, foot_targets[side], thigh_len, shin_len, knee_pole, knee_pos, ankle_pos);
				// A knee never goes through the floor: turn it outward and up just far enough.
				if (prone > 0.f && knee_pos[2] < in.ground_z + 2.f * s)
				{
					const vec clear_pole = unit(add(world_up, scale(body_left, sign)));
					float low = 0.f, high = 1.f;
					for (int n = 0; n < 10; ++n)
					{
						const float w = 0.5f * (low + high);
						knee_pole = unit(add(knee_poles[side], scale(sub(clear_pole, knee_poles[side]), w)));
						solve_two_bone(hip_pos, foot_targets[side], thigh_len, shin_len, knee_pole, knee_pos, ankle_pos);
						(knee_pos[2] < in.ground_z + 2.f * s ? low : high) = w;
					}
				}

				const vec bind_thigh = sub(rig.bind[leg.knee].position, rig.bind[leg.hip].position);
				const vec bind_shin = sub(rig.bind[leg.ankle].position, rig.bind[leg.knee].position);
				const vec solved_thigh = sub(knee_pos, hip_pos);
				const vec solved_shin = sub(ankle_pos, knee_pos);

				// Use explicit anatomical knee-hinge axis (+Y left in MWR bind space)
				// so straight-legged bind models can never flip 180 degrees.
				const auto orient_leg_seg = [](vec bind_dir, vec solved_dir, vec old_hinge, vec new_hinge) noexcept -> quat
				{
					const vec bd = unit(bind_dir), sd = unit(solved_dir);
					vec on = sub(old_hinge, scale(bd, dot(old_hinge, bd)));
					on = length(on) > 1e-4f ? unit(on) : vec{0.f, 1.f, 0.f};
					vec nn = sub(new_hinge, scale(sd, dot(new_hinge, sd)));
					nn = length(nn) > 1e-4f ? unit(nn) : on;
					return normalize(multiply(hands::arm_segment_frame(sd, nn), conjugate(hands::arm_segment_frame(bd, on))));
				};
				// The hinge follows from the side the knee points to, so a splayed or
				// lying leg never flips and a straight one stays defined.
				vec solved_hinge = cross(knee_pole, unit(sub(ankle_pos, hip_pos)));
				if (length(solved_hinge) < 1e-3f) solved_hinge = body_left;
				solved_hinge = unit(solved_hinge);
				const vec bind_hinge{0.f, 1.f, 0.f};
				const quat upper_rot = orient_leg_seg(bind_thigh, solved_thigh, bind_hinge, solved_hinge);
				const quat lower_rot = orient_leg_seg(bind_shin, solved_shin, bind_hinge, solved_hinge);

				bone_delta[leg.hip] = upper_rot;
				out_bones[leg.hip].position = hip_pos;
				out_bones[leg.hip].rotation = normalize(multiply(upper_rot, rig.bind[leg.hip].rotation));

				bone_delta[leg.knee] = lower_rot;
				out_bones[leg.knee].position = knee_pos;
				out_bones[leg.knee].rotation = normalize(multiply(lower_rot, rig.bind[leg.knee].rotation));

				// Foot orientation: flat on ground at foot_yaw (or pitched back when prone).
				const float fy = foot_yaws[side];
				const vec foot_left{-std::sin(fy), std::cos(fy), 0.f};
				const float fp = foot_pitches[side];
				const quat ankle_delta = normalize(multiply(axis_angle(foot_left, fp), yaw_quat(fy)));
				bone_delta[leg.ankle] = ankle_delta;
				out_bones[leg.ankle].position = ankle_pos;
				out_bones[leg.ankle].rotation = normalize(multiply(ankle_delta, rig.bind[leg.ankle].rotation));

				if (leg.ball >= 0)
				{
					const vec local_ball = scale(sub(rig.bind[leg.ball].position, rig.bind[leg.ankle].position), s);
					bone_delta[leg.ball] = ankle_delta;
					out_bones[leg.ball].position = add(ankle_pos, rotate(ankle_delta, local_ball));
					out_bones[leg.ball].rotation = normalize(multiply(ankle_delta, rig.bind[leg.ball].rotation));
				}

				out.feet[side] = ankle_pos;
			}

			// 8. Re-propagate non-core descendants (kneepads, holsters on thigh, boots/toes,
			//    clavicle children, gear) so every child bone follows its updated parent!
			auto is_direct_ik = [&](int idx) -> bool
			{
				if (idx == rig.mainroot || idx == rig.spinelower || idx == rig.spineupper ||
					idx == rig.spine4 || idx == rig.neck) return true;
				for (int s2 = 0; s2 < 2; ++s2)
				{
					if (idx == rig.legs[s2].hip || idx == rig.legs[s2].knee ||
						idx == rig.legs[s2].ankle || idx == rig.legs[s2].ball ||
						idx == rig.arms[s2].clavicle || idx == rig.arms[s2].shoulder ||
						idx == rig.arms[s2].elbow || idx == rig.arms[s2].wrist) return true;
				}
				return false;
			};
			for (int n = 0; n < rig.count; ++n)
			{
				const int i = rig.order[n];
				if (is_direct_ik(i)) continue;
				const int p = rig.parent[i];
				if (p < 0) continue;
				const vec local_off = scale(sub(rig.bind[i].position, rig.bind[p].position), s);
				bone_delta[i] = bone_delta[p];
				out_bones[i].position = add(out_bones[p].position, rotate(bone_delta[p], local_off));
				out_bones[i].rotation = normalize(multiply(bone_delta[i], rig.bind[i].rotation));
			}

			initialized_ = true;
			generation_ = in.generation;
			out.valid = true;
			out.pelvis = pelvis_pos;
			out.scale = s;
			out.body_yaw = body_yaw_ * 57.29577951308232f;
			out.crouch_blend = crouch_blend_;
			out.prone_blend = prone;
			return true;
		}
	};
}
