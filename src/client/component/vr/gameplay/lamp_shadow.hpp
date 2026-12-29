#pragma once
#include <array>
#include <string>

namespace vr::gameplay::lamp_shadow
{
	// Let nearby lamps include this scene object in their shadow maps. Call with
	// every submission; the link ends shortly after the calls stop.
	void link(unsigned object, const std::array<float, 3>& center, float radius) noexcept;
	std::string status();
}
