#pragma once
#include <string_view>
#include <span>
namespace game { struct XModel; struct XSurface; }
#include <array>
#include "viewmodel_policy.hpp"
#include <string>

namespace vr::gameplay::weapons::viewmodel_visibility
{
	// Main asset-owner preparation; read-only source metadata, immutable GPU subset.
	bool prepare_skinned_part(game::XModel* model,std::string_view bone,bool subtree = false);
	bool prepare_skinned_parts(game::XModel* model,std::span<const std::string_view> bones,bool subtree);
	// Multi-LOD permissive skinned cut for full-body player models (hides arms/neck
	// subtrees on the player's own DObj without affecting NPCs using the same XModel).
	// "Complete" means no forearm surface of the nearest LOD had to be left uncut;
	// otherwise the note names the first one. A model without forearms is complete.
	bool prepare_skinned_body_cut(game::XModel* model,std::span<const std::string_view> root_bones,unsigned& marker_bone,bool& complete,std::string& note);
	struct skin_state {const void* object{};float model_scale{1.f};bool size_failed{};};
	skin_state skin_object(const void* object) noexcept;
	void restore_skin_object(skin_state) noexcept;
	// One assembled visibility snapshot per solved viewmodel pose. Producers
	// combine cosmetic/interaction masks before publish; this renderer knows
	// nothing about ammo, gestures, weapons' native identities or grip actions.
	bool ready(part_visibility mode) noexcept;
	void publish(const void* object, const void* matrices, std::uint32_t epoch,
		const part_mask& bits, part_visibility mode, int omitted_arm_root = -1,
		const std::array<const game::XSurface*,8>& hidden_surfaces = {}) noexcept;
	std::string status();
}
