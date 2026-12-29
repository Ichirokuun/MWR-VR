#pragma once
#include <string_view>

namespace vr::gameplay::full_body
{
	// Mods add player models under their own names, e.g. "h1_gfl_ump40_viewhands"
	// with "h1_gfl_ump40_viewbody". The hand model is the one the script selected,
	// so a body with the same name is the player's own. Zero means no relation.
	// Native hands ("viewhands_...") have nothing before the marker and keep the
	// ordinary ranking. "..._viewhands_player" is the same character's scripted pair.
	inline int counterpart_score(std::string_view hands, std::string_view model) noexcept
	{
		constexpr std::string_view marker{"viewhands"};
		const auto split = hands.find(marker);
		if (split == std::string_view::npos || !split || !model.starts_with(hands.substr(0, split))) return 0;
		model.remove_prefix(split);
		auto after = hands.substr(split + marker.size());
		constexpr std::string_view scripted{"_player"};
		if (after.ends_with(scripted) && !model.ends_with(after)) after.remove_suffix(scripted.size());
		if (!model.ends_with(after)) return 0;
		model.remove_suffix(after.size());
		return model == "viewbody" ? 300 : model == "body" ? 200 : model == "worldbody" ? 100 : 0;
	}
	inline bool counterpart_head(std::string_view hands, std::string_view model) noexcept
	{
		const auto split = hands.find("viewhands");
		return split != std::string_view::npos && split && model.starts_with(hands.substr(0, split)) && model.substr(split) == "head";
	}
}
