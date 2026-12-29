#include <std_include.hpp>
#include "full_body_ik.hpp"
#include "full_body_policy.hpp"
#include "lamp_shadow.hpp"
#include "body_equipment.hpp"
#include "body_item_display.hpp"
#include "hands/solved_arms_bridge.hpp"
#include "viewmodel_visibility.hpp"
#include "../settings.hpp"
#include "view_aimed_weapon.hpp"
#include "fixed_sniper.hpp"
#include "scripted_motion.hpp"
#include "native_player_life.hpp"
#include "weapon_carry_runtime.hpp"
#include "../first_person_size.hpp"
#include "../head_pose_bridge.hpp"
#include "../controller_input.hpp"
#include "../engine_stereo_view.hpp"
#include "../player_height.hpp"
#include "component/scene_models.hpp"
#include "component/scene_skeletal_model.hpp"
#include "component/fastfiles.hpp"
#include "component/scheduler.hpp"
#include "component/command.hpp"
#include "component/console.hpp"
#include "game/dvars.hpp"
#include "game/game.hpp"
#include "loader/component_loader.hpp"
#include <utils/hook.hpp>
#include <utils/hook_validation.hpp>
#include <utils/io.hpp>
#include <utils/native_memory.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <mutex>
#include <string>
#include <vector>

namespace vr::gameplay::full_body
{
	namespace
	{
		constexpr std::uintptr_t config_string = 0x1401A2F10;
		constexpr std::uintptr_t predicted_state = 0x1420E67A0;
		// MWR Stream_TouchDObjAndCheck (called by CG_AddViewWeapon at 0x14018de7d):
		// streams every texture on the DObj at first-person priority (2048x2048 mip 0).
		constexpr std::uintptr_t stream_touch_dobj = 0x1401FCED0;
		bool stream_touch_verified{};

		game::dvar_t* enabled_dvar{};
		game::dvar_t* item_display_dvar{};
		game::dvar_t* back_offset_dvar{};
		std::atomic_bool alive{true};
		std::atomic_uint64_t submissions{}, rejections{}, stream_touches{};

		scene_models::skeletal_model skeleton;
		scene_models::skeletal_model shadow_skeleton;
		scene_models::skeletal_model shadow_head;
		std::array<std::atomic<const void*>, 2> shadow_objects{};
		game::XModel* active_model{};
		const void* active_bind{};
		game::XModel* active_head_model{};
		const void* active_head_bind{};
		game::XModel* last_hands_model{};
		bool search_done{};
		std::string active_model_name;
		std::string active_head_name;
		std::string hands_model_name;
		std::string rejected_models; // Better matches which could not be used, and why.
		std::string loaded_bodies; // Mod player bodies in this level.
		std::string skeleton_report; // Skeletons of the rejected matches.
		const char* state_reason = "not initialized";

		bool is_shadow_only_object(const void* object) noexcept
		{
			if (!object) return false;
			return object == shadow_objects[0].load(std::memory_order_acquire) ||
				object == shadow_objects[1].load(std::memory_order_acquire);
		}

		struct head_rig_info
		{
			bool valid{};
			unsigned count{};
			int spine4{-1}, neck{-1}, head{-1};
			int root_anchor_kind{}; // 0 = spine4, 1 = neck, 2 = head
			std::array<int, 256> parent{};
			std::array<hands::bone, 256> bind{};
		};

		body_rig rig;
		head_rig_info head_rig;
		solver ik_solver;
		weapons::part_mask cut_mask{};
		bool cut_ready{};
		bool fold_own_arms{}; // Not all could be cut off.
		std::string arms_note;
		std::array<float, 2> sleeve_ends{}; // Past each shoulder, for the status.
		std::array<float, 2> arms_pull{}; // Draws sleeves which could not be trimmed back into the torso.
		std::chrono::steady_clock::time_point last_solve_at{};

		struct published_pose
		{
			bool valid{};
			std::uint64_t generation{};
			std::chrono::steady_clock::time_point at{};
			hands::vec head_position{};
			std::array<hands::vec, 2> shoulders{};
			std::array<hands::vec, 2> feet{};
			hands::vec pelvis{};
			float body_yaw{};
			float crouch_blend{};
			float prone_blend{};
		};
		std::mutex pose_mutex;
		published_pose latest_pose{};

		std::string to_lower(std::string_view s)
		{
			std::string out(s.size(), '\0');
			std::transform(s.begin(), s.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		game::XModel* player_hands_model()
		{
			const auto index = *reinterpret_cast<const std::uint16_t*>(predicted_state + 0x3e);
			if (!index || index >= 2048) return nullptr;
			const auto* name = utils::hook::invoke<const char*>(config_string, index + 0xa80);
			if (!name || !*name || strnlen_s(name, 256) == 256) return nullptr;
			auto* model = game::DB_FindXAssetHeader(game::ASSET_TYPE_XMODEL, name, 0).model;
			return model && model->name && std::string_view(model->name) == name ? model : nullptr;
		}

		bool extract_rig(game::XModel* model, body_rig& out)
		{
			out = {};
			const auto reject = [&](const char* reason) { out.rejection = reason; return false; };
			if (!model || !model->name || !model->numBones || model->numBones > 254 || !model->boneNames || !model->baseMat)
				return reject("no usable bones");
			// Composite models are assembled by native code into another skeleton.
			if (model->flags & 0x400) return reject("composite model");
			const int roots = model->numRootBones;
			if (!roots || roots > model->numBones || (roots < model->numBones && !model->parentList))
				return reject("unsupported root bones");

			std::array<std::string_view, 256> names{};
			std::array<int, 256> parents{};
			std::array<hands::bone, 256> binds{};
			for (int i = 0; i < model->numBones; ++i)
			{
				const auto* bn = game::SL_ConvertToString(model->boneNames[i]);
				if (!bn || strnlen_s(bn, 128) == 128) return reject("unnamed bone");
				const int dist = i >= roots ? model->parentList[i - roots] : 0;
				if (i >= roots && (dist <= 0 || dist > i)) return reject("unsupported hierarchy");
				names[i] = bn;
				parents[i] = i >= roots ? (i - dist) : -1;
				const auto& bm = model->baseMat[i];
				binds[i].rotation = {bm.quat[0], bm.quat[1], bm.quat[2], bm.quat[3]};
				binds[i].position = {bm.trans[0], bm.trans[1], bm.trans[2]};
				binds[i].weight = 2.f;
			}
			return build_body_rig({names.data(), size_t(model->numBones)},
				{parents.data(), size_t(model->numBones)},
				{binds.data(), size_t(model->numBones)}, out);
		}

		std::string describe(const game::XModel& model)
		{
			auto out = std::format("model={} bones={} roots={} composites={} flags={:#x}\n", model.name, model.numBones,
				model.numRootBones, model.numCompositeModels, static_cast<unsigned>(model.flags));
			if (!model.boneNames || !model.parentList || !model.baseMat) return out;
			for (int i = 0; i < model.numBones; ++i)
			{
				const auto* name = game::SL_ConvertToString(model.boneNames[i]);
				const auto& b = model.baseMat[i];
				out += std::format("{} {} parent={} at={:.2f},{:.2f},{:.2f}\n", i, name ? name : "?",
					i >= model.numRootBones ? i - model.parentList[i - model.numRootBones] : -1, b.trans[0], b.trans[1], b.trans[2]);
			}
			return out;
		}

		bool extract_head_rig(game::XModel* model, head_rig_info& out)
		{
			out = {};
			if (!model || !model->name || !model->numBones || model->numBones > 254 ||
				model->numRootBones != 1 || !model->boneNames || !model->baseMat || (model->flags & 0x400))
				return false;
			if (model->numBones > 1 && !model->parentList) return false;
			out.count = model->numBones;
			for (unsigned i = 0; i < out.count; ++i)
			{
				const auto* bn = game::SL_ConvertToString(model->boneNames[i]);
				if (!bn || strnlen_s(bn, 128) == 128) return false;
				const std::string_view name{bn};
				if (i == 0)
				{
					out.parent[0] = -1;
					if (name == "j_neck") out.root_anchor_kind = 1;
					else if (name == "j_head") out.root_anchor_kind = 2;
					else out.root_anchor_kind = 0;
				}
				else
				{
					const int dist = model->parentList[i - 1];
					if (dist <= 0 || dist > int(i)) return false;
					out.parent[i] = int(i) - dist;
				}
				if (name == "j_spine4") out.spine4 = int(i);
				else if (name == "j_neck") out.neck = int(i);
				else if (name == "j_head") out.head = int(i);
				const auto& bm = model->baseMat[i];
				out.bind[i].rotation = hands::normalize({bm.quat[0], bm.quat[1], bm.quat[2], bm.quat[3]});
				out.bind[i].position = {bm.trans[0], bm.trans[1], bm.trans[2]};
				out.bind[i].weight = 2.f;
				for (float x : out.bind[i].position) if (!std::isfinite(x)) return false;
			}
			out.valid = true;
			return true;
		}

		int score_body_model(std::string_view candidate_raw, std::string_view hands_raw)
		{
			const auto name = to_lower(candidate_raw);
			const auto hands = to_lower(hands_raw);
			// Exclude worldbodies (hollow torso), dead/damaged, dogs, civilians, severed parts.
			if (!name.starts_with("body_") && !name.starts_with("fullbody_")) return -1000;
			for (const std::string_view bad : {"worldbody", "corpse", "dead", "burnt", "burned", "severed",
				"dog", "civ", "hostage", "prisoner", "vip", "zakhaev", "alasad", "price", "gaz", "soap",
				"macmillan", "griggs", "jackson", "vasquez", "kamarov", "pilot_dead", "wounded", "injured",
				"mp_", "gib", "ragdoll", "charred", "headless_no",
				// Enemy factions: the player is always SAS or USMC.
				"arab", "opfor", "russian", "spetsnaz", "ultranat", "loyalist"})
			{
				if (name.find(bad) != std::string::npos) return -500;
			}

			int score = 10;
			if (name.starts_with("body_sp_")) score += 60;
			else if (name.starts_with("body_")) score += 20;

			// Match faction & camo tokens from the player's viewhands model.
			const auto match_token = [&](std::string_view tok, int pts)
			{
				if (hands.find(tok) != std::string::npos && name.find(tok) != std::string::npos)
					score += pts;
			};
			match_token("sas", 120);
			match_token("usmc", 120);
			match_token("marine", 100);
			match_token("woodland", 80);
			match_token("desert", 80);
			match_token("urban", 80);
			match_token("ct", 70);
			match_token("black", 60);
			match_token("ghillie", 140);
			match_token("sniper", 70);
			match_token("wet", 60);
			match_token("arctic", 80);
			match_token("army", 80);
			match_token("force", 40);

			// Some viewhands carry no faction name (viewmodel_base_viewhands).
			if (name.find("usmc") != std::string::npos || name.find("sas_") != std::string::npos) score += 50;

			// Common MWR viewhands naming -> body_sp faction mapping.
			if (hands.find("black_kit") != std::string::npos &&
				(name.find("sas_ct") != std::string::npos || name.find("sas_urban") != std::string::npos))
				score += 110;
			if (hands.find("marine") != std::string::npos && name.find("usmc") != std::string::npos)
				score += 110;
			if (hands.find("usmc") != std::string::npos && name.find("usmc") != std::string::npos)
				score += 40;
			if (hands.find("sas") != std::string::npos && name.find("sas") != std::string::npos)
				score += 40;

			// Prefer standard assault/rifleman torso silhouettes.
			if (name.find("assault") != std::string::npos) score += 15;
			if (name.find("rifleman") != std::string::npos) score += 15;
			if (name.find("specops") != std::string::npos) score += 10;
			if (name.find("complete") != std::string::npos) score -= 20; // Prefer headless body_sp_*

			return score;
		}

		struct body_candidate
		{
			game::XModel* model{};
			int score{};
			bool counterpart{}; // The mod's own body for these hands.
		};

		// Best match first; equal scores keep the native asset order.
		std::vector<body_candidate> find_body_models(std::string_view hands_name)
		{
			struct scan_ctx
			{
				std::string_view hands;
				std::vector<body_candidate> found;
				std::string bodies;
			} ctx{hands_name, {}, {}};

			game::DB_EnumXAssets_Internal(game::ASSET_TYPE_XMODEL, [](game::XAssetHeader header, void* data)
			{
				auto* c = static_cast<scan_ctx*>(data);
				auto* m = header.model;
				if (!m || !m->name) return;
				const std::string_view n{m->name, strnlen_s(m->name, 128)};
				if (const auto at = n.find("_viewbody"); at != std::string_view::npos && at && c->bodies.size() < 600)
					c->bodies.append(" ").append(n);
				// A mod's own player body always beats a soldier.
				const int counterpart = counterpart_score(c->hands, n);
				c->found.push_back({m, counterpart ? 1000 + counterpart : score_body_model(n, c->hands), counterpart != 0});
			}, &ctx, false);

			std::stable_sort(ctx.found.begin(), ctx.found.end(),
				[](const body_candidate& a, const body_candidate& b) { return a.score > b.score; });
			loaded_bodies = std::move(ctx.bodies);
			return std::move(ctx.found);
		}

		int score_head_model(std::string_view candidate_raw, std::string_view body_raw, std::string_view hands_raw)
		{
			const auto name = to_lower(candidate_raw);
			const auto body = to_lower(body_raw);
			const auto hands = to_lower(hands_raw);
			if (!name.starts_with("head_")) return -1000;
			for (const std::string_view bad : {"corpse", "dead", "burnt", "burned", "severed", "dog", "gib", "ragdoll", "charred", "mp_"})
				if (name.find(bad) != std::string::npos) return -500;

			int score = 10;
			// Prefer friendly heads matching the player's body/hands faction, but still allow fallback.
			for (const std::string_view enemy : {"arab", "opfor", "russian", "spetsnaz", "ultranat", "ultra_nationalist", "loyalist", "zakhaev", "alasad"})
				if (name.find(enemy) != std::string::npos) score -= 40;
			if (name.starts_with("head_sp_")) score += 40;
			const auto match = [&](std::string_view tok, int pts)
			{
				if ((body.find(tok) != std::string::npos || hands.find(tok) != std::string::npos) &&
					name.find(tok) != std::string::npos)
					score += pts;
			};
			match("sas", 100);
			match("usmc", 100);
			match("marine", 80);
			match("woodland", 60);
			match("desert", 60);
			match("urban", 60);
			match("ct", 60);
			match("ghillie", 90);
			match("force", 40);
			return score;
		}

		game::XModel* find_best_head_model(std::string_view body_name, std::string_view hands_name)
		{
			struct scan_ctx
			{
				std::string_view body, hands;
				game::XModel* best{};
				int best_score{-9999};
			} ctx{body_name, hands_name};

			game::DB_EnumXAssets_Internal(game::ASSET_TYPE_XMODEL, [](game::XAssetHeader header, void* data)
			{
				auto* c = static_cast<scan_ctx*>(data);
				auto* m = header.model;
				if (!m || !m->name || !m->numBones || m->numBones > 254 || m->numRootBones != 1 ||
					!m->baseMat || (m->flags & 0x400))
					return;
				const std::string_view n{m->name, strnlen_s(m->name, 128)};
				int score = score_head_model(n, c->body, c->hands);
				if (counterpart_head(c->hands, n) && m->boneNames)
				{
					// Only heads which attach to the neck can follow the body.
					const auto* root = game::SL_ConvertToString(m->boneNames[0]);
					const std::string_view name{root ? root : ""};
					if (name == "j_spine4" || name == "j_neck" || name == "j_head") score = 1000;
				}
				if (score <= c->best_score) return;
				c->best = m;
				c->best_score = score;
			}, &ctx, false);
			return ctx.best;
		}

		// Compensate MWR's 1-frame skinned placement lag just like hands/component.cpp.
		bool pose_provider_lag(const void* view, std::span<game::DObjAnimMat> bones) noexcept
		{
			if (!view) return false;
			std::array<float, 3> view_offset{};
			std::memcpy(view_offset.data(), static_cast<const std::byte*>(view) + 0x58, sizeof(view_offset));
			const auto lag = engine_stereo_view::placement_lag(view_offset);
			for (auto& b : bones)
			{
				b.trans[0] += lag[0];
				b.trans[1] += lag[1];
				b.trans[2] += lag[2];
			}
			return true;
		}

		void pose_observer_visibility(const void* object, const void* matrices, std::uint32_t epoch, float) noexcept
		{
			if (cut_ready)
			{
				weapons::viewmodel_visibility::publish(object, matrices, epoch, cut_mask,
					weapons::part_visibility::skinned_groups);
			}
		}

		void retire_all()
		{
			shadow_objects[0].store(nullptr, std::memory_order_release);
			shadow_objects[1].store(nullptr, std::memory_order_release);
			if (skeleton.valid() || shadow_skeleton.valid() || shadow_head.valid())
			{
				game::R_SyncRenderThread();
				skeleton.reset();
				shadow_skeleton.reset();
				shadow_head.reset();
			}
			active_model = nullptr;
			active_bind = nullptr;
			active_head_model = nullptr;
			active_head_bind = nullptr;
			last_hands_model = nullptr;
			search_done = false;
			active_model_name.clear();
			active_head_name.clear();
			hands_model_name.clear();
			rejected_models.clear();
			loaded_bodies.clear();
			skeleton_report.clear();
			rig = {};
			head_rig = {};
			ik_solver.reset();
			hands::solved_arms_bridge::reset();
			cut_mask = {};
			cut_ready = false;
			fold_own_arms = false;
			arms_note.clear();
			arms_pull = {};
			equipment::torso_clearance = 0.f;
			equipment::torso_drop = 0.f;
			last_solve_at = {};
			{
				const std::lock_guard lock(pose_mutex);
				latest_pose = {};
			}
			state_reason = "retired on unload";
		}

		void sync_item_display_mode() noexcept
		{
			// Applies with and without the full body: arms-only play can also show icons or nothing.
			if (item_display_dvar)
				body_item_display::current_mode.store(item_display_dvar->current.integer, std::memory_order_relaxed);
		}

		void ensure_model_ready()
		{
			sync_item_display_mode();
			if (!alive.load() || !game::CL_IsCgameInitialized()) return;
			if (!enabled_dvar || !enabled_dvar->current.enabled) return;
			if (!weapons::viewmodel_visibility::ready(weapons::part_visibility::skinned_groups))
			{
				state_reason = "skinned visibility hook not ready";
				return;
			}
			auto* hands_m = player_hands_model();
			if (hands_m != last_hands_model)
			{
				last_hands_model = hands_m;
				hands_model_name = (hands_m && hands_m->name) ? hands_m->name : "";
				search_done = false;
			}
			if (active_model && active_model->baseMat == active_bind && skeleton.valid() && search_done)
				return;
			if (search_done && !active_model) return;

			search_done = true;
			rejected_models.clear();
			skeleton_report.clear();
			int described{};
			const auto reject = [&](const body_candidate& c, const char* reason)
			{
				if (!c.counterpart) return;
				rejected_models += std::format("{}{}: {}", rejected_models.empty() ? "" : "; ", c.model->name, reason);
				if (described++ < 4) skeleton_report += describe(*c.model);
			};

			game::XModel* found{};
			body_rig next_rig{};
			auto sleeves = weapons::viewmodel_visibility::sleeve_starts(hands_m);
			for (auto& start : sleeves) if (start) *start *= first_person_size::value();
			for (const auto& c : find_body_models(hands_model_name))
			{
				if (!extract_rig(c.model, next_rig)) { reject(c, next_rig.rejection); continue; }

				// Each sleeve ends just inside the VR arm's sleeve: no gap at the shoulder,
				// and never two sleeves around one arm. The head never clips the camera.
				constexpr std::array<std::string_view, 3> head_bones{"j_neck", "j_head", "j_helmet"};
				const auto trimmed = weapons::viewmodel_visibility::prepare_trimmed_body(c.model, head_bones, sleeves);
				if (c.model == active_model && c.model->baseMat == active_bind && skeleton.valid()) return;

				if (skeleton.valid() || shadow_skeleton.valid() || shadow_head.valid())
				{
					shadow_objects[0].store(nullptr, std::memory_order_release);
					shadow_objects[1].store(nullptr, std::memory_order_release);
					game::R_SyncRenderThread();
					skeleton.reset();
					shadow_skeleton.reset();
					shadow_head.reset();
				}
				active_model = nullptr;
				active_bind = nullptr;
				active_model_name.clear();

				// These bodies have the same hands as the VR ones. Never show both.
				fold_own_arms = !trimmed.complete && (c.counterpart || c.score < 0);
				arms_note = fold_own_arms ? trimmed.note : std::string{};
				sleeve_ends = trimmed.ends;
				arms_pull = fold_own_arms ? trimmed.pull : std::array<float, 2>{};
				cut_ready = trimmed.ready && arms_pull == std::array<float, 2>{};
				cut_mask = cut_ready ? trimmed.mask : weapons::part_mask{};

				if (skeleton.create(c.model, pose_provider_lag, pose_observer_visibility))
				{
					found = c.model;
					break;
				}
				reject(c, "native skeleton rejected");
				if (!c.counterpart) break;
			}
			if (!found)
			{
				state_reason = "no suitable body XModel loaded in level";
				return;
			}

			// Create uncut shadow-only body (full arms + torso + legs) and head caster DObjs.
			// Both are hidden from primary VR eyes (vis[0]=0) while casting full sun/spot shadows.
			if (shadow_skeleton.create(found, pose_provider_lag, nullptr))
				shadow_objects[0].store(shadow_skeleton.object_ptr(), std::memory_order_release);

			active_head_model = find_best_head_model(found->name ? found->name : "", hands_model_name);
			active_head_bind = active_head_model ? active_head_model->baseMat : nullptr;
			active_head_name = (active_head_model && active_head_model->name) ? active_head_model->name : "";
			head_rig = {};
			if (active_head_model && extract_head_rig(active_head_model, head_rig) &&
				shadow_head.create(active_head_model, pose_provider_lag, nullptr))
			{
				shadow_objects[1].store(shadow_head.object_ptr(), std::memory_order_release);
			}
			else
			{
				active_head_model = nullptr;
				active_head_bind = nullptr;
				active_head_name.clear();
				head_rig = {};
			}

			active_model = found;
			active_bind = found->baseMat;
			active_model_name = found->name ? found->name : "";
			rig = next_rig;
			ik_solver.reset();
			state_reason = cut_ready ? "ready (sleeves/head cut)" : "ready (uncut)";
			console::info("[VR full body] Using %s for hands %s\n", active_model_name.c_str(),
				hands_model_name.empty() ? "none" : hands_model_name.c_str());
			if (fold_own_arms) console::info("[VR full body] Own arms tucked away: %s\n", arms_note.c_str());
			if (!rejected_models.empty()) console::info("[VR full body] Not usable: %s\n", rejected_models.c_str());
		}

		bool should_suppress(const game::playerState_s* ps)
		{
			if (!ps) return true;
			if (!enabled_dvar || !enabled_dvar->current.enabled) { state_reason = "disabled by vr_fullBody"; return true; }
			if (player_life::dead(ps)) { state_reason = "player dead"; return true; }
			if (view_aimed::gunship()) { state_reason = "AC-130 gunship"; return true; }
			if (fixed_sniper::current(ps).epoch) { state_reason = "fixed sniper view"; return true; }
			// Suppress during scripted worldbody / vehicle passenger links to avoid double bodies.
			if (scripted_motion::linked_parent() > 0) { state_reason = "linked to scripted body/vehicle"; return true; }
			// Hide when the player is in spectator/intermission/cinematic camera.
			const auto* raw_ps = reinterpret_cast<const std::byte*>(ps);
			if (std::to_integer<unsigned>(raw_ps[2]) >= 2 && std::to_integer<unsigned>(raw_ps[2]) <= 3)
			{
				state_reason = "non-gameplay pm_type";
				return true;
			}
			return false;
		}

		void clear_published_pose()
		{
			equipment::torso_clearance = 0.f;
			equipment::torso_drop = 0.f;
			const std::lock_guard lock(pose_mutex);
			latest_pose.valid = false;
		}

		void submit_full_body()
		{
			if (!alive.load() || !game::CL_IsCgameInitialized()) return;
			const auto* ps = game::CG_GetPredictedPlayerState(0);
			if (should_suppress(ps))
			{
				clear_published_pose();
				return;
			}
			if (!skeleton.valid() || !active_model || active_model->baseMat != active_bind || !rig.valid)
			{
				clear_published_pose();
				return;
			}

			head_pose_bridge::spatial_frame spatial{};
			if (!head_pose_bridge::get_spatial_frame(spatial))
			{
				state_reason = "spatial frame unavailable";
				clear_published_pose();
				return;
			}

			const auto now = std::chrono::steady_clock::now();
			const float dt = last_solve_at.time_since_epoch().count()
				? std::clamp(std::chrono::duration<float>(now - last_solve_at).count(), 0.001f, 0.05f)
				: 0.011f;
			last_solve_at = now;

			solver_input in{};
			in.head_position = spatial.head_position;
			in.head_forward = spatial.head_forward;
			in.head_up = spatial.head_up;
			in.head_yaw_axis = spatial.head_yaw_axis;
			in.units_per_meter = spatial.units_per_meter;
			// Use the rendered camera's ground level rather than predictedPlayerState::origin[2],
			// which sits ~30 inches ahead of the interpolated camera during sprint (slopes pull torso down).
			in.ground_z = (spatial.has_native_origin && std::isfinite(ps->viewHeightCurrent) && ps->viewHeightCurrent > 1.f)
				? (spatial.native_origin[2] - ps->viewHeightCurrent)
				: ps->origin[2];
			in.velocity = {ps->velocity[0], ps->velocity[1], ps->velocity[2]};
			in.ducked = (ps->pm_flags & game::PMF_DUCKED) != 0;
			in.prone = (ps->pm_flags & game::PMF_PRONE) != 0;
			// MWR playerState_s::groundEntityNum (+0x20): 3999 while jumping or falling.
			std::uint16_t ground_entity{};
			std::memcpy(&ground_entity, reinterpret_cast<const std::byte*>(ps) + 0x20, sizeof(ground_entity));
			const bool ladder = (ps->pm_flags & game::PMF_LADDER) != 0;
			in.airborne = !ladder && ground_entity == game::ENTITYNUM_NONE;
			in.on_ground = !ladder && !in.airborne;
			in.mounted = view_aimed::mounted();
			in.height_scale = player_height::body_scale.load();
			in.back_offset_meters = back_offset_dvar ? back_offset_dvar->current.value : 0.f;
			in.dt = dt;
			in.generation = spatial.generation;

			const auto ctrl = controller_input::latest();
			if (ctrl.focused && ctrl.reference_generation == spatial.generation)
			{
				for (int h = 0; h < 2; ++h)
				{
					head_pose_bridge::world_pose wp{};
					if (ctrl.grip[h].valid && head_pose_bridge::tracking_to_world(spatial, ctrl.grip[h].tracking, wp))
					{
						in.hands_valid[h] = true;
						in.hand_positions[h] = wp.position;
					}
				}
			}
			const auto vr_arms = hands::solved_arms_bridge::latest(spatial.generation);
			in.vr_arm_valid = vr_arms.valid;
			in.vr_arm_shoulder = vr_arms.shoulder;
			in.vr_arm_elbow = vr_arms.elbow;
			in.vr_arm_wrist = vr_arms.wrist;

			std::array<hands::bone, 256> solved{};
			solver_output out{};
			if (!ik_solver.solve(rig, in, {solved.data(), size_t(rig.count)}, out))
			{
				++rejections;
				state_reason = "IK solver rejected";
				clear_published_pose();
				return;
			}

			const auto to_native = [&](const std::array<hands::bone, 256>& bones, std::array<game::DObjAnimMat, 256>& to)
			{
				for (int i = 0; i < rig.count; ++i)
				{
					for (int n = 0; n < 4; ++n) to[i].quat[n] = bones[i].rotation[n];
					for (int n = 0; n < 3; ++n) to[i].trans[n] = bones[i].position[n];
					to[i].transWeight = 2.f;
				}
			};
			std::array<game::DObjAnimMat, 256> mats{}, seen{};
			to_native(solved, mats);
			if (fold_own_arms)
			{
				auto folded = solved;
				fold_arms(rig, out.scale, {folded.data(), size_t(rig.count)}, arms_pull);
				to_native(folded, seen);
			}
			else seen = mats;

			if (stream_touch_verified && skeleton.object_ptr())
			{
				(void)utils::hook::invoke<int>(stream_touch_dobj, skeleton.object_ptr());
				++stream_touches;
			}
			const bool has_shadow_body = shadow_skeleton.valid();
			// Visible cut torso+upper-arms+legs (VR eyes only when shadow_skeleton handles shadows).
			if (!skeleton.submit({seen.data(), size_t(rig.count)},
				has_shadow_body ? scene_models::no_cast_shadow : 0u, 1.f))
			{
				++rejections;
				state_reason = "skeletal_model::submit failed";
				clear_published_pose();
				return;
			}
			// Shadow-only uncut body (full moving arms + torso + legs) and HMD-tracked head.
			if (has_shadow_body)
				(void)shadow_skeleton.submit({mats.data(), size_t(rig.count)}, 0u, 1.f);
			// Reaches the feet, head and outstretched arms.
			lamp_shadow::link((has_shadow_body ? shadow_skeleton : skeleton).scene_object(), out.pelvis, 60.f);
			if (shadow_head.valid() && active_head_model && active_head_model->baseMat == active_head_bind && head_rig.valid)
			{
				// MWR head_* models are authored in j_spine4 local bone space (+X up, +Y forward, +Z left).
				// Attach directly onto the body's solved j_spine4 -> j_neck -> j_head chain (identical to
				// native MWR NPCs) and drive neck/head rotation from the HMD clamped to natural human limits.
				const float authored_eye_h = std::max(55.f, rig.neck_height + 5.f);
				const float s = (60.f / authored_eye_h) * std::clamp(in.height_scale, 0.82f, 1.18f);
				int anchor_idx = rig.spine4;
				bool anchored = rig.has_spine4 && head_rig.root_anchor_kind == 0;
				if (head_rig.root_anchor_kind == 1 && rig.neck >= 0) { anchor_idx = rig.neck; anchored = true; }
				else if (head_rig.root_anchor_kind == 2 && rig.head >= 0) { anchor_idx = rig.head; anchored = true; }

				const hands::quat anchor_delta = hands::normalize(hands::multiply(
					solved[anchor_idx].rotation, hands::conjugate(rig.bind[anchor_idx].rotation)));
				const hands::quat base_frame = hands::normalize(hands::multiply(
					rig.bind[anchor_idx].rotation, hands::conjugate(head_rig.bind[0].rotation)));

				// Decompose HMD orientation relative to body yaw and clamp to natural human neck range.
				const float body_yaw_rad = out.body_yaw * 0.017453292519943295f;
				const float cy = std::cos(body_yaw_rad), sy = std::sin(body_yaw_rad);
				const hands::vec b_fwd{cy, sy, 0.f};
				const hands::vec b_left{-sy, cy, 0.f};
				const hands::vec hf = hands::unit(spatial.head_forward);
				const hands::vec hu = hands::unit(spatial.head_up);
				const hands::vec lf{hands::dot(hf, b_fwd), hands::dot(hf, b_left), hf[2]};
				const hands::vec lu{hands::dot(hu, b_fwd), hands::dot(hu, b_left), hu[2]};

				const float rel_yaw = std::clamp(std::atan2(lf[1], lf[0]), -1.22f, 1.22f);
				const float rel_pitch = std::clamp(std::asin(std::clamp(-lf[2], -0.99f, 0.99f)), -0.96f, 1.05f);
				const float cy_rel = std::cos(rel_yaw), sy_rel = std::sin(rel_yaw);
				const float cp_rel = std::cos(rel_pitch), sp_rel = std::sin(rel_pitch);
				const hands::vec yp_fwd{cy_rel * cp_rel, sy_rel * cp_rel, -sp_rel};
				const hands::vec yp_left{-sy_rel, cy_rel, 0.f};
				const hands::vec yp_up = hands::unit(hands::cross(yp_fwd, yp_left));
				const float rel_roll = std::clamp(std::atan2(-hands::dot(lu, yp_left), hands::dot(lu, yp_up)), -0.61f, 0.61f);

				const float h_yaw = body_yaw_rad + rel_yaw;
				const hands::quat q_hyaw = yaw_quat(h_yaw);
				const hands::vec h_left{-std::sin(h_yaw), std::cos(h_yaw), 0.f};
				const hands::quat q_hpitch = axis_angle(h_left, rel_pitch);
				const hands::quat q_yp = hands::normalize(hands::multiply(q_hpitch, q_hyaw));
				const hands::vec pitched_fwd = hands::rotate(q_yp, {1.f, 0.f, 0.f});
				const hands::quat head_world_delta = hands::normalize(hands::multiply(axis_angle(pitched_fwd, rel_roll), q_yp));
				const hands::quat neck_world_delta = slerp(anchor_delta, head_world_delta, 0.45f);

				std::array<hands::vec, 256> h_pos{};
				std::array<hands::quat, 256> h_delta{};
				std::array<game::DObjAnimMat, 256> h_mats{};
				for (unsigned i = 0; i < head_rig.count; ++i)
				{
					if (i == 0)
					{
						h_pos[0] = solved[anchor_idx].position;
						if (head_rig.head == 0) h_delta[0] = head_world_delta;
						else if (head_rig.neck == 0) h_delta[0] = neck_world_delta;
						else h_delta[0] = anchor_delta;
					}
					else
					{
						const int p = head_rig.parent[i];
						const hands::vec local_off = hands::rotate(base_frame,
							hands::scale(hands::sub(head_rig.bind[i].position, head_rig.bind[p].position), s));
						h_pos[i] = hands::add(h_pos[p], hands::rotate(h_delta[p], local_off));
						if (int(i) == head_rig.head) h_delta[i] = head_world_delta;
						else if (int(i) == head_rig.neck) h_delta[i] = neck_world_delta;
						else h_delta[i] = h_delta[p];
					}
					const hands::quat wq = hands::normalize(hands::multiply(
						h_delta[i], hands::multiply(base_frame, head_rig.bind[i].rotation)));
					h_mats[i].quat[0] = wq[0]; h_mats[i].quat[1] = wq[1]; h_mats[i].quat[2] = wq[2]; h_mats[i].quat[3] = wq[3];
					h_mats[i].trans[0] = h_pos[i][0]; h_mats[i].trans[1] = h_pos[i][1]; h_mats[i].trans[2] = h_pos[i][2];
					h_mats[i].transWeight = 2.f;
				}
				if (!anchored)
				{
					// The body has no bone of this name: put the skull's base below and behind the eyes.
					const auto pivot = unsigned(std::max(0, head_rig.head));
					const hands::vec wanted = hands::add(spatial.head_position, hands::rotate(head_world_delta, {-3.f * s, 0.f, -3.5f * s}));
					const hands::vec shift = hands::sub(wanted, h_pos[pivot]);
					for (unsigned i = 0; i < head_rig.count; ++i) for (int axis = 0; axis < 3; ++axis) h_mats[i].trans[axis] += shift[axis];
				}
				(void)shadow_head.submit({h_mats.data(), head_rig.count}, 0u, 1.f);
				lamp_shadow::link(shadow_head.scene_object(), spatial.head_position, 16.f);
			}

			++submissions;
			sync_item_display_mode();
			// Compute chest equipment clearance directly from the solved torso front surface
			// so flashbang, frag, knife, and claymore always sit clearly in front of the vest
			// without clipping into the torso at any height, crouch, or look-down angle.
			const float body_s = std::clamp(in.height_scale, 0.82f, 1.18f);
			const float spine4_fwd_m = hands::dot(
				hands::sub(solved[rig.spine4].position, in.head_position), in.head_yaw_axis[0]) /
				spatial.units_per_meter;
			const float target_fwd_m = spine4_fwd_m + 0.255f * body_s;
			equipment::torso_clearance = std::clamp(target_fwd_m - 0.045f, 0.06f, 0.20f);
			equipment::torso_drop = 0.08f;
			state_reason = cut_ready ? "active (cut)" : "active (uncut)";
			const std::lock_guard lock(pose_mutex);
			latest_pose = {true, spatial.generation, now, spatial.head_position, out.shoulders, out.feet, out.pelvis,
				out.body_yaw, out.crouch_blend, out.prone_blend};
		}
	}

	std::string status()
	{
		published_pose p;
		{
			const std::lock_guard lock(pose_mutex);
			p = latest_pose;
		}
		return std::format(
			"[VR full body] enabled={} state=\"{}\" model=\"{}\" shadow_head=\"{}\" hands=\"{}\" bones={} cut={} stream_touch={}/{} "
			"submitted={} rejected={} yaw={:.1f} crouch={:.2f} prone={:.2f} "
			"pelvis=({:.1f},{:.1f},{:.1f}) feetL=({:.1f},{:.1f},{:.1f}) feetR=({:.1f},{:.1f},{:.1f})\n",
			enabled_dvar && enabled_dvar->current.enabled, state_reason, active_model_name, active_head_name, hands_model_name,
			rig.count, cut_ready, stream_touch_verified, stream_touches.load(),
			submissions.load(), rejections.load(), p.body_yaw, p.crouch_blend, p.prone_blend,
			p.pelvis[0], p.pelvis[1], p.pelvis[2],
			p.feet[0][0], p.feet[0][1], p.feet[0][2],
			p.feet[1][0], p.feet[1][1], p.feet[1][2]) +
			(rejected_models.empty() ? std::string{} : "  rejected: " + rejected_models + '\n') +
			std::format("  sleeves end at {:.1f}/{:.1f}{}\n", sleeve_ends[0], sleeve_ends[1], arms_pull[0] > 0 || arms_pull[1] > 0 ? ", drawn back" : "") +
			(fold_own_arms ? "  own arms tucked away: " + arms_note + '\n' : std::string{}) +
			(loaded_bodies.empty() ? std::string{} : "  mod bodies:" + loaded_bodies + '\n') + lamp_shadow::status();
	}

	class component final : public component_interface
	{
	public:
		void post_unpack() override
		{
			constexpr std::array<std::uint8_t, 9> touch_sig{0x40, 0x55, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
			std::array<std::uint8_t, touch_sig.size()> touch_mask{};
			touch_mask.fill(0xff);
			stream_touch_verified = bool(utils::hook_validation::verify_masked_bytes(
				reinterpret_cast<void*>(stream_touch_dobj), {touch_sig.data(), touch_mask.data(), touch_sig.size()}));
			enabled_dvar = dvars::register_bool(settings::full_body.name, settings::full_body.default_value,
				game::DVAR_FLAG_SAVED, "Render a full-body IK player torso and legs in VR");
			static auto display_modes = settings::body_item_display.values;
			item_display_dvar = dvars::register_enum(settings::body_item_display.name, display_modes.data(),
				settings::body_item_display.default_index, game::DVAR_FLAG_SAVED,
				"How stowed body items appear, with or without the full body (items, icons, none)");
			sync_item_display_mode();
			back_offset_dvar = dvars::register_float("vr_bodyBackOffset", 0.f, -0.1f, 0.3f, game::DVAR_FLAG_SAVED,
				"Moves the full body further back from your eyes, in metres (negative: closer)");
			body_item_icons::initialize();
			scheduler::loop(ensure_model_ready, scheduler::pipeline::main);
			scene_models::on_submit(submit_full_body);
			scene_models::on_suppress_primary_visibility(is_shadow_only_object);
			fastfiles::on_pre_unload(retire_all);
			command::add("vr_fullbody_status", []
			{
				const auto text = status();
				console::info("%s", text.c_str());
				if (!skeleton_report.empty() && utils::io::write_file_atomic("minidumps/overlord-body.txt", text + skeleton_report))
					console::info("  skeletons saved to minidumps/overlord-body.txt\n");
			});
		}

		void pre_destroy() override
		{
			body_item_icons::shutdown();
			alive.store(false);
		}
	};
}

REGISTER_COMPONENT(vr::gameplay::full_body::component)
