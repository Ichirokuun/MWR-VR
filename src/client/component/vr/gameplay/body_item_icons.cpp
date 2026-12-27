#include <std_include.hpp>
#include "body_item_display.hpp"
#include "../eye_composition.hpp"
#include "../spatial_panel_renderer.hpp"
#include "../engine_stereo_view.hpp"
#include "component/fastfiles.hpp"
#include "component/command.hpp"
#include "component/console.hpp"
#include "game/game.hpp"
#include "loader/component_loader.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vr::gameplay::body_item_icons
{
	namespace
	{
		constexpr unsigned tile_px = 128;
		constexpr unsigned atlas_cols = 4;
		constexpr unsigned atlas_rows = 2;
		constexpr unsigned atlas_w = tile_px * atlas_cols;
		constexpr unsigned atlas_h = tile_px * atlas_rows;

		std::atomic_bool alive{true};
		std::atomic_uint64_t drawn_pairs{}, failures{};

		// Icon art on a 100x100 canvas (+y down, as in SVG). Operations apply in order; each adds or cuts.
		enum class shape : std::uint8_t { fill, disc, line };
		struct point { float x, y; };
		struct icon_op
		{
			shape type;
			bool add;
			float radius; // disc radius or half line width
			std::uint8_t count;
			std::array<point, 12> points;
		};

		constexpr icon_op knife_ops[]{
		{shape::fill,true,0.f,5,{{{83.9f,16.1f},{79.7f,31.6f},{50.7f,62.f},{38.f,49.3f},{63.4f,23.8f}}}},
		{shape::line,false,1.2f,2,{{{74.f,28.8f},{50.f,52.8f}}}},
		{shape::fill,true,0.f,8,{{{33.f,44.3f},{55.7f,67.f},{55.7f,71.2f},{54.2f,72.6f},{50.f,72.6f},{27.4f,50.f},{27.4f,45.8f},{28.8f,44.3f}}}},
		{shape::disc,true,3.f,1,{{{30.9f,46.5f}}}},
		{shape::disc,true,3.f,1,{{{53.5f,69.1f}}}},
		{shape::disc,true,3.f,1,{{{29.5f,47.9f}}}},
		{shape::disc,true,3.f,1,{{{52.1f,70.5f}}}},
		{shape::fill,true,0.f,8,{{{35.2f,57.8f},{42.2f,64.8f},{42.2f,67.7f},{28.1f,81.8f},{25.3f,81.8f},{18.2f,74.7f},{18.2f,71.9f},{32.3f,57.8f}}}},
		{shape::disc,true,2.f,1,{{{33.7f,59.2f}}}},
		{shape::disc,true,2.f,1,{{{40.8f,66.3f}}}},
		{shape::disc,true,2.f,1,{{{19.6f,73.3f}}}},
		{shape::disc,true,2.f,1,{{{26.7f,80.4f}}}},
		{shape::line,false,1.3f,2,{{{29.5f,60.6f},{39.4f,70.5f}}}},
		{shape::line,false,1.3f,2,{{{25.3f,64.8f},{35.2f,74.7f}}}},
		{shape::line,false,1.3f,2,{{{21.f,69.1f},{30.9f,79.f}}}},
		{shape::fill,true,0.f,8,{{{16.8f,73.3f},{26.7f,83.2f},{26.7f,87.5f},{26.f,88.2f},{21.7f,88.2f},{11.8f,78.3f},{11.8f,74.f},{12.5f,73.3f}}}},
		{shape::disc,true,3.f,1,{{{14.6f,75.5f}}}},
		{shape::disc,true,3.f,1,{{{24.5f,85.4f}}}},
		{shape::disc,true,3.f,1,{{{13.9f,76.2f}}}},
		{shape::disc,true,3.f,1,{{{23.8f,86.1f}}}},
		};
		constexpr icon_op flashbang_ops[]{
		{shape::fill,true,0.f,8,{{{35.f,32.f},{63.f,32.f},{65.f,34.f},{65.f,40.f},{63.f,42.f},{35.f,42.f},{33.f,40.f},{33.f,34.f}}}},
		{shape::disc,true,2.f,1,{{{35.f,34.f}}}},
		{shape::disc,true,2.f,1,{{{63.f,34.f}}}},
		{shape::disc,true,2.f,1,{{{35.f,40.f}}}},
		{shape::disc,true,2.f,1,{{{63.f,40.f}}}},
		{shape::fill,true,0.f,4,{{{36.f,42.f},{62.f,42.f},{62.f,82.f},{36.f,82.f}}}},
		{shape::fill,true,0.f,8,{{{35.f,82.f},{63.f,82.f},{65.f,84.f},{65.f,91.f},{63.f,93.f},{35.f,93.f},{33.f,91.f},{33.f,84.f}}}},
		{shape::disc,true,2.f,1,{{{35.f,84.f}}}},
		{shape::disc,true,2.f,1,{{{63.f,84.f}}}},
		{shape::disc,true,2.f,1,{{{35.f,91.f}}}},
		{shape::disc,true,2.f,1,{{{63.f,91.f}}}},
		{shape::disc,false,4.2f,1,{{{44.f,51.f}}}},
		{shape::disc,false,4.2f,1,{{{54.f,62.f}}}},
		{shape::disc,false,4.2f,1,{{{44.f,73.f}}}},
		{shape::fill,true,0.f,8,{{{43.f,22.f},{56.f,22.f},{57.f,23.f},{57.f,31.f},{56.f,32.f},{43.f,32.f},{42.f,31.f},{42.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{43.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{56.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{43.f,31.f}}}},
		{shape::disc,true,1.f,1,{{{56.f,31.f}}}},
		{shape::fill,true,0.f,8,{{{41.f,15.f},{58.f,15.f},{60.f,17.f},{60.f,21.f},{58.f,23.f},{41.f,23.f},{39.f,21.f},{39.f,17.f}}}},
		{shape::disc,true,2.f,1,{{{41.f,17.f}}}},
		{shape::disc,true,2.f,1,{{{58.f,17.f}}}},
		{shape::disc,true,2.f,1,{{{41.f,21.f}}}},
		{shape::disc,true,2.f,1,{{{58.f,21.f}}}},
		{shape::line,true,3.f,4,{{{55.f,18.f},{68.f,23.f},{73.f,36.f},{73.f,66.f}}}},
		{shape::disc,true,11.f,1,{{{29.f,19.f}}}},
		{shape::disc,false,6.5f,1,{{{29.f,19.f}}}},
		{shape::line,true,1.75f,2,{{{37.f,19.f},{43.f,19.f}}}},
		};
		constexpr icon_op frag_ops[]{
		{shape::disc,true,29.f,1,{{{47.f,63.f}}}},
		{shape::line,false,1.75f,2,{{{18.f,63.f},{76.f,63.f}}}},
		{shape::fill,true,0.f,8,{{{39.f,26.f},{55.f,26.f},{57.f,28.f},{57.f,35.f},{55.f,37.f},{39.f,37.f},{37.f,35.f},{37.f,28.f}}}},
		{shape::disc,true,2.f,1,{{{39.f,28.f}}}},
		{shape::disc,true,2.f,1,{{{55.f,28.f}}}},
		{shape::disc,true,2.f,1,{{{39.f,35.f}}}},
		{shape::disc,true,2.f,1,{{{55.f,35.f}}}},
		{shape::fill,true,0.f,8,{{{43.f,15.f},{52.f,15.f},{54.f,17.f},{54.f,26.f},{52.f,28.f},{43.f,28.f},{41.f,26.f},{41.f,17.f}}}},
		{shape::disc,true,2.f,1,{{{43.f,17.f}}}},
		{shape::disc,true,2.f,1,{{{52.f,17.f}}}},
		{shape::disc,true,2.f,1,{{{43.f,26.f}}}},
		{shape::disc,true,2.f,1,{{{52.f,26.f}}}},
		{shape::line,true,3.25f,4,{{{52.f,18.f},{66.f,22.f},{77.f,38.f},{79.f,58.f}}}},
		{shape::disc,true,11.f,1,{{{27.f,21.f}}}},
		{shape::disc,false,6.5f,1,{{{27.f,21.f}}}},
		{shape::line,true,1.75f,2,{{{35.f,21.f},{42.f,21.f}}}},
		};
		constexpr icon_op smoke_ops[]{
		{shape::fill,true,0.f,8,{{{31.f,46.f},{53.f,46.f},{57.f,50.f},{57.f,91.f},{53.f,95.f},{31.f,95.f},{27.f,91.f},{27.f,50.f}}}},
		{shape::disc,true,4.f,1,{{{31.f,50.f}}}},
		{shape::disc,true,4.f,1,{{{53.f,50.f}}}},
		{shape::disc,true,4.f,1,{{{31.f,91.f}}}},
		{shape::disc,true,4.f,1,{{{53.f,91.f}}}},
		{shape::fill,false,0.f,4,{{{27.f,58.f},{57.f,58.f},{57.f,63.f},{27.f,63.f}}}},
		{shape::fill,false,0.f,4,{{{27.f,79.f},{57.f,79.f},{57.f,84.f},{27.f,84.f}}}},
		{shape::fill,true,0.f,8,{{{36.f,37.f},{48.f,37.f},{49.f,38.f},{49.f,45.f},{48.f,46.f},{36.f,46.f},{35.f,45.f},{35.f,38.f}}}},
		{shape::disc,true,1.f,1,{{{36.f,38.f}}}},
		{shape::disc,true,1.f,1,{{{48.f,38.f}}}},
		{shape::disc,true,1.f,1,{{{36.f,45.f}}}},
		{shape::disc,true,1.f,1,{{{48.f,45.f}}}},
		{shape::line,true,2.5f,3,{{{48.f,39.f},{62.f,45.f},{64.f,70.f}}}},
		{shape::disc,true,9.f,1,{{{45.f,24.f}}}},
		{shape::disc,true,12.f,1,{{{59.f,17.f}}}},
		{shape::disc,true,10.f,1,{{{74.f,22.f}}}},
		{shape::disc,true,9.f,1,{{{68.f,30.f}}}},
		{shape::disc,true,8.f,1,{{{55.f,29.f}}}},
		};
		constexpr icon_op claymore_ops[]{
		{shape::fill,true,0.f,10,{{{8.f,36.f},{22.f,32.f},{50.f,30.f},{78.f,32.f},{92.f,36.f},{92.f,66.f},{78.f,62.f},{50.f,60.f},{22.f,62.f},{8.f,66.f}}}},
		{shape::line,false,1.5f,3,{{{17.f,44.f},{50.f,41.f},{83.f,44.f}}}},
		{shape::line,false,3.f,2,{{{30.f,52.f},{70.f,52.f}}}},
		{shape::fill,true,0.f,8,{{{25.f,22.f},{33.f,22.f},{34.f,23.f},{34.f,31.f},{33.f,32.f},{25.f,32.f},{24.f,31.f},{24.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{25.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{33.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{25.f,31.f}}}},
		{shape::disc,true,1.f,1,{{{33.f,31.f}}}},
		{shape::fill,true,0.f,8,{{{67.f,22.f},{75.f,22.f},{76.f,23.f},{76.f,31.f},{75.f,32.f},{67.f,32.f},{66.f,31.f},{66.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{67.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{75.f,23.f}}}},
		{shape::disc,true,1.f,1,{{{67.f,31.f}}}},
		{shape::disc,true,1.f,1,{{{75.f,31.f}}}},
		{shape::fill,true,0.f,8,{{{45.f,23.f},{55.f,23.f},{56.f,24.f},{56.f,29.f},{55.f,30.f},{45.f,30.f},{44.f,29.f},{44.f,24.f}}}},
		{shape::disc,true,1.f,1,{{{45.f,24.f}}}},
		{shape::disc,true,1.f,1,{{{55.f,24.f}}}},
		{shape::disc,true,1.f,1,{{{45.f,29.f}}}},
		{shape::disc,true,1.f,1,{{{55.f,29.f}}}},
		{shape::line,true,2.5f,2,{{{28.f,60.f},{18.f,88.f}}}},
		{shape::line,true,2.5f,2,{{{28.f,60.f},{36.f,88.f}}}},
		{shape::line,true,2.5f,2,{{{72.f,60.f},{64.f,88.f}}}},
		{shape::line,true,2.5f,2,{{{72.f,60.f},{82.f,88.f}}}},
		};
		constexpr icon_op weapon_ops[]{
		{shape::fill,true,0.f,5,{{{10.f,27.f},{90.f,27.f},{92.f,31.f},{92.f,44.f},{10.f,44.f}}}},
		{shape::fill,true,0.f,4,{{{13.f,21.f},{20.f,21.f},{20.f,27.f},{13.f,27.f}}}},
		{shape::fill,true,0.f,4,{{{82.f,22.f},{87.f,22.f},{87.f,27.f},{82.f,27.f}}}},
		{shape::line,false,1.1f,2,{{{17.f,31.f},{17.f,40.f}}}},
		{shape::line,false,1.1f,2,{{{22.f,31.f},{22.f,40.f}}}},
		{shape::line,false,1.1f,2,{{{27.f,31.f},{27.f,40.f}}}},
		{shape::line,false,0.9f,2,{{{33.f,44.f},{92.f,44.f}}}},
		{shape::fill,true,0.f,5,{{{14.f,45.f},{86.f,45.f},{86.f,52.f},{56.f,54.f},{14.f,54.f}}}},
		{shape::fill,true,0.f,6,{{{17.f,50.f},{43.f,52.f},{35.f,83.f},{33.f,87.f},{13.f,87.f},{11.f,83.f}}}},
		{shape::line,true,2.25f,4,{{{41.f,66.f},{55.f,66.f},{61.f,62.f},{62.f,53.f}}}},
		{shape::line,true,2.f,3,{{{48.f,53.f},{46.f,60.f},{49.f,63.f}}}},
		};
		constexpr icon_op flare_ops[]{
		{shape::fill,true,0.f,11,{{{50.f,3.f},{58.f,18.f},{66.f,26.f},{67.f,36.f},{61.f,45.f},{50.f,48.f},{39.f,45.f},{33.f,36.f},{35.f,24.f},{43.f,29.f},{43.f,17.f}}}},
		{shape::fill,false,0.f,6,{{{50.f,24.f},{57.f,35.f},{56.f,42.f},{50.f,44.f},{44.f,42.f},{43.f,35.f}}}},
		{shape::fill,true,0.f,8,{{{42.f,52.f},{58.f,52.f},{59.f,53.f},{59.f,58.f},{58.f,59.f},{42.f,59.f},{41.f,58.f},{41.f,53.f}}}},
		{shape::disc,true,1.f,1,{{{42.f,53.f}}}},
		{shape::disc,true,1.f,1,{{{58.f,53.f}}}},
		{shape::disc,true,1.f,1,{{{42.f,58.f}}}},
		{shape::disc,true,1.f,1,{{{58.f,58.f}}}},
		{shape::fill,true,0.f,4,{{{43.f,59.f},{57.f,59.f},{57.f,88.f},{43.f,88.f}}}},
		{shape::fill,true,0.f,8,{{{43.f,88.f},{57.f,88.f},{59.f,90.f},{59.f,94.f},{57.f,96.f},{43.f,96.f},{41.f,94.f},{41.f,90.f}}}},
		{shape::disc,true,2.f,1,{{{43.f,90.f}}}},
		{shape::disc,true,2.f,1,{{{57.f,90.f}}}},
		{shape::disc,true,2.f,1,{{{43.f,94.f}}}},
		{shape::disc,true,2.f,1,{{{57.f,94.f}}}},
		{shape::line,false,1.5f,2,{{{43.f,67.f},{57.f,67.f}}}},
		{shape::line,true,2.f,2,{{{27.f,14.f},{32.f,20.f}}}},
		{shape::line,true,2.f,2,{{{73.f,14.f},{68.f,20.f}}}},
		};
		constexpr icon_op magazine_ops[]{
		{shape::fill,true,0.f,9,{{{29.f,25.f},{61.f,25.f},{64.f,45.f},{70.f,65.f},{79.f,83.f},{49.f,94.f},{39.f,74.f},{33.f,52.f},{29.f,35.f}}}},
		{shape::line,false,1.6f,4,{{{39.f,33.f},{42.f,52.f},{48.f,70.f},{56.f,86.f}}}},
		{shape::line,false,1.6f,4,{{{50.f,32.f},{53.f,50.f},{59.f,68.f},{67.f,83.f}}}},
		{shape::fill,true,0.f,4,{{{47.f,92.f},{81.f,80.f},{85.f,88.f},{51.f,100.f}}}},
		{shape::line,false,1.2f,2,{{{47.f,91.f},{81.f,79.f}}}},
		{shape::fill,true,0.f,7,{{{29.f,13.f},{52.f,13.f},{61.f,17.f},{66.f,19.f},{61.f,21.f},{52.f,23.f},{29.f,23.f}}}},
		{shape::line,false,1.f,2,{{{37.f,12.f},{37.f,24.f}}}},
		};

		float sd_circle(float x, float y, float cx, float cy, float r) noexcept
		{
			return std::hypot(x - cx, y - cy) - r;
		}

		float smoothstep(float a, float b, float x) noexcept
		{
			const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
			return t * t * (3.f - 2.f * t);
		}

		bool covers(const icon_op& op, const float x, const float y) noexcept
		{
			const auto& p = op.points;
			if (op.type == shape::disc) return sd_circle(x, y, p[0].x, p[0].y, op.radius) <= 0.f;
			if (op.type == shape::line)
			{
				for (unsigned i = 0; i + 1 < op.count; ++i)
				{
					const float ex = p[i + 1].x - p[i].x, ey = p[i + 1].y - p[i].y;
					const float wx = x - p[i].x, wy = y - p[i].y;
					const float length = ex * ex + ey * ey;
					const float t = length > 1e-6f ? std::clamp((wx * ex + wy * ey) / length, 0.f, 1.f) : 0.f;
					if (std::hypot(wx - ex * t, wy - ey * t) <= op.radius) return true;
				}
				return false;
			}
			bool inside{};
			for (unsigned i = 0, j = op.count - 1u; i < op.count; j = i++)
				if ((p[i].y > y) != (p[j].y > y) && x < (p[j].x - p[i].x) * (y - p[i].y) / (p[j].y - p[i].y) + p[i].x)
					inside = !inside;
			return inside;
		}

		template <std::size_t N>
		bool inside_art(const icon_op (&ops)[N], const float x, const float y) noexcept
		{
			bool set{};
			for (const auto& op : ops)
				if (set != op.add && covers(op, x, y)) set = op.add;
			return set;
		}

		bool inside_icon(body_item_display::icon_kind kind, const float x, const float y) noexcept
		{
			switch (kind)
			{
			case body_item_display::icon_kind::knife: return inside_art(knife_ops, x, y);
			case body_item_display::icon_kind::flashbang: return inside_art(flashbang_ops, x, y);
			case body_item_display::icon_kind::frag: return inside_art(frag_ops, x, y);
			case body_item_display::icon_kind::smoke: return inside_art(smoke_ops, x, y);
			case body_item_display::icon_kind::claymore: return inside_art(claymore_ops, x, y);
			case body_item_display::icon_kind::weapon: return inside_art(weapon_ops, x, y);
			case body_item_display::icon_kind::flare: return inside_art(flare_ops, x, y);
			case body_item_display::icon_kind::magazine: return inside_art(magazine_ops, x, y);
			default: return false;
			}
		}

		bool build_atlas(ID3D11Device* device,
			Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view) noexcept
		{
			std::vector<std::uint32_t> pixels(atlas_w * atlas_h, 0u);
			const float aa = 2.4f / static_cast<float>(tile_px);

			for (unsigned idx = 0; idx < static_cast<unsigned>(body_item_display::icon_kind::count); ++idx)
			{
				const unsigned col = idx % atlas_cols;
				const unsigned row = idx / atlas_cols;
				const auto kind = static_cast<body_item_display::icon_kind>(idx);

				for (unsigned py = 0; py < tile_px; ++py)
				{
					const float ny = 1.f - 2.f * (static_cast<float>(py) + 0.5f) / static_cast<float>(tile_px);
					for (unsigned px = 0; px < tile_px; ++px)
					{
						const float nx = 2.f * (static_cast<float>(px) + 0.5f) / static_cast<float>(tile_px) - 1.f;

						// Subtle frosted dark circular badge + crisp light ring + crisp white SVG icon.
						const float d_disc = sd_circle(nx, ny, 0.f, 0.f, 0.88f);
						const float bg_cov = 1.f - smoothstep(-aa, aa, d_disc);
						const float d_ring = std::abs(sd_circle(nx, ny, 0.f, 0.f, 0.84f)) - 0.032f;
						const float ring_cov = 1.f - smoothstep(-aa, aa, d_ring);

						// 4x4 supersampled coverage of the icon canvas, which spans +-0.72 of the badge.
						float icon_cov = 0.f;
						if (std::abs(nx) < 0.75f && std::abs(ny) < 0.75f)
							for (unsigned s = 0; s < 16; ++s)
							{
								const float sx = nx + (static_cast<float>(s % 4) - 1.5f) * 0.5f / static_cast<float>(tile_px);
								const float sy = ny + (static_cast<float>(s / 4) - 1.5f) * 0.5f / static_cast<float>(tile_px);
								if (inside_icon(kind, (sx / 0.72f + 1.f) * 50.f, (1.f - sy / 0.72f) * 50.f)) icon_cov += 1.f / 16.f;
							}

						// Source-over composition in premultiplied sRGB RGBA for spatial_panel::layer_ps.
						float pr = 0.06f * (bg_cov * 0.54f);
						float pg = 0.09f * (bg_cov * 0.54f);
						float pb = 0.12f * (bg_cov * 0.54f);
						float pa = bg_cov * 0.54f;
						const auto over_pm = [&](float sr, float sg, float sb, float sa) noexcept
						{
							const float inv = 1.f - sa;
							pr = sr * sa + pr * inv;
							pg = sg * sa + pg * inv;
							pb = sb * sa + pb * inv;
							pa = sa + pa * inv;
						};
						if (ring_cov > 0.f) over_pm(0.86f, 0.92f, 0.96f, ring_cov * 0.78f);
						if (icon_cov > 0.f) over_pm(0.97f, 0.99f, 1.00f, icon_cov * 0.96f);

						const auto to_u8 = [](float v) noexcept -> std::uint32_t
						{
							return static_cast<std::uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f);
						};
						const std::uint32_t rgba =
							to_u8(pr) | (to_u8(pg) << 8) | (to_u8(pb) << 16) | (to_u8(pa) << 24);
						pixels[(row * tile_px + py) * atlas_w + (col * tile_px + px)] = rgba;
					}
				}
			}

			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = atlas_w;
			desc.Height = atlas_h;
			desc.MipLevels = 1;
			desc.ArraySize = 1;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.Usage = D3D11_USAGE_IMMUTABLE;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

			D3D11_SUBRESOURCE_DATA init{};
			init.pSysMem = pixels.data();
			init.SysMemPitch = atlas_w * sizeof(std::uint32_t);

			if (FAILED(device->CreateTexture2D(&desc, &init, &texture))) return false;
			if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)))
			{
				texture.Reset();
				return false;
			}
			return true;
		}

		struct render_state
		{
			std::uint64_t id{};
			std::uint64_t device_gen{};
			Microsoft::WRL::ComPtr<ID3D11Texture2D> atlas_tex;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> atlas_srv;
			std::array<std::array<spatial_panel::image_layer, static_cast<std::size_t>(body_item_display::slot_id::count)>, 2> layers{};
			unsigned count{};
			bool left_drawn{};
		};

		thread_local render_state pair;
		thread_local spatial_panel::renderer renderer;

		bool prepare(const eye_composition::event& event, ID3D11DeviceContext* context)
		{
			pair.id = event.pair_id;
			pair.count = 0;
			pair.left_drawn = false;
			if (body_item_display::current() == body_item_display::mode::none || !event.model_origins.valid) return false;

			if (!pair.atlas_srv || pair.device_gen != event.device_generation)
			{
				pair.atlas_srv.Reset();
				pair.atlas_tex.Reset();
				Microsoft::WRL::ComPtr<ID3D11Device> device;
				context->GetDevice(&device);
				if (!device || !build_atlas(device.Get(), pair.atlas_tex, pair.atlas_srv)) return false;
				pair.device_gen = event.device_generation;
			}

			const auto markers = body_item_display::snapshot_fresh();
			std::array<spatial_panel::matrix, 2> vp{};
			for (unsigned eye = 0; eye < 2; ++eye)
			{
				const auto& slot = event.views.eyes[eye];
				if (slot.pair_id != event.pair_id || slot.output_eye != eye) return false;
				std::memcpy(vp[eye].data(),
					slot.bytes.data() + engine_stereo_view::h2_current_view_projection_offset,
					sizeof(spatial_panel::matrix));
			}

			const hands::vec mid_eye{
				0.5f * (event.model_origins.eyes[0][0] + event.model_origins.eyes[1][0]),
				0.5f * (event.model_origins.eyes[0][1] + event.model_origins.eyes[1][1]),
				0.5f * (event.model_origins.eyes[0][2] + event.model_origins.eyes[1][2]),
			};

			for (const auto& m : markers)
			{
				if (!m.active) continue;
				// The magazine position has no stowed model, so it is marked in item mode too.
				if (!body_item_display::show_svg_icons() && m.icon != body_item_display::icon_kind::magazine) continue;
				const hands::vec to_eye_raw = hands::sub(mid_eye, m.position);
				const float dist = hands::length(to_eye_raw);
				if (dist < 1.f || dist > m.units_per_meter * 2.5f) continue;
				const hands::vec to_eye = hands::scale(to_eye_raw, 1.f / dist);

				// Build gimbal-lock-free billboard basis facing the player's eyes, even at -90 deg straight down.
				hands::vec right = hands::sub(m.body_right, hands::scale(to_eye, hands::dot(m.body_right, to_eye)));
				if (hands::length(right) < 1e-3f) right = m.body_right;
				right = hands::unit(right);
				const hands::vec up = hands::unit(hands::cross(to_eye, right));

				const float size = 0.072f * m.units_per_meter;
				spatial_panel::quad world{};
				if (!spatial_panel::billboard(m.position, right, up, size, size, world)) continue;

				std::array<spatial_panel::projected_quad, 2> projected{};
				bool ok = true;
				for (unsigned eye = 0; eye < 2; ++eye)
				{
					if (!spatial_panel::project(world, event.model_origins.eyes[eye], vp[eye], m.units_per_meter * 0.06f, projected[eye]))
					{
						ok = false;
						break;
					}
				}
				if (!ok) continue;

				const unsigned tile_idx = static_cast<unsigned>(m.icon);
				const unsigned col = tile_idx % atlas_cols;
				const unsigned row = tile_idx / atlas_cols;
				const spatial_panel::vec4 uv{
					static_cast<float>(col) / static_cast<float>(atlas_cols),
					static_cast<float>(row) / static_cast<float>(atlas_rows),
					1.f / static_cast<float>(atlas_cols),
					1.f / static_cast<float>(atlas_rows)
				};
				for (unsigned eye = 0; eye < 2; ++eye)
					pair.layers[eye][pair.count] = {pair.atlas_srv.Get(), projected[eye], uv};
				++pair.count;
			}
			return pair.count != 0;
		}

		void present(const eye_composition::event& event,
			ID3D11DeviceContext* context,
			ID3D11ShaderResourceView*,
			ID3D11RenderTargetView* destination) noexcept
		{
			if (!alive.load() || event.eye > 1) return;
			try
			{
				if (event.eye == 0 && !prepare(event, context)) return;
				if (pair.id != event.pair_id || !pair.atlas_srv || !pair.count ||
					(event.eye == 1 && !pair.left_drawn))
					return;
				if (!renderer.draw_layers(context, destination, pair.layers[event.eye].data(), pair.count, event.width, event.height))
				{
					++failures;
					pair.count = 0;
					return;
				}
				if (!event.eye)
					pair.left_drawn = true;
				else
				{
					++drawn_pairs;
					pair.count = 0;
				}
			}
			catch (...)
			{
				++failures;
				pair.count = 0;
			}
		}
		eye_composition::consumer_registration registration;
	}

	void initialize()
	{
		alive.store(true);
		registration = eye_composition::register_consumer(present, eye_composition::layer::body_equipment);
		fastfiles::on_pre_unload(body_item_display::clear_all);
		command::add("vr_body_icons_status", []
		{
			const auto msg = std::format("[VR body icons] mode={} drawn_pairs={} failures={}\n",
				static_cast<int>(body_item_display::current()), drawn_pairs.load(), failures.load());
			console::print_text(console::con_type_info, msg);
		});
	}

	void shutdown()
	{
		alive.store(false);
		registration = {};
	}
}
