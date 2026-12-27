#pragma once
#include "component/scene_surface_layout.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace vr::gameplay::weapons
{
	struct skin_partition { bool valid{}; unsigned removed{}; std::vector<std::uint16_t> retained; };
	// H2 blend stream: vertices are grouped by influence count; each vertex
	// stores first boneOffset, then (boneOffset, weight) for added influences.
	// Only complete single-part triangles can be hidden. Mixed ownership fails
	// before publication, never truncating the receiver at the part boundary.
	inline skin_partition partition_skin(std::span<const std::int16_t,8> counts,
		std::span<const std::uint16_t> blend, std::span<const std::uint16_t> triangles,
		unsigned vertices,unsigned bones,const std::array<bool,256>& selected)
	{
		if (!vertices || vertices>65535 || !bones || bones>256 ||
			triangles.empty() || triangles.size()%3 || triangles.size()>65535*3) return {};
		size_t expected{}, vertex_count{};
		for (size_t i=0;i<8;++i) { if (counts[i]<0) return {}; vertex_count+=counts[i]; expected+=counts[i]*(2*i+1); }
		if (vertex_count!=vertices || expected!=blend.size()) return {};
		std::vector<bool> member(vertices); size_t at{},vertex{};
		for (size_t extra=0;extra<8;++extra) for (int n=0;n<counts[extra];++n,++vertex)
		{
			bool inside=false,outside=false;
			for (size_t k=0;k<=extra;++k)
			{
				const unsigned offset=blend[at+(k ? 2*k-1 : 0)];
				if (offset%64 || offset/64>=bones) return {};
				(selected[offset/64] ? inside : outside)=true;
			}
			if (inside && outside) return {};
			member[vertex]=inside; at+=2*extra+1;
		}
		skin_partition result; result.retained.reserve(triangles.size());
		for (size_t t=0;t<triangles.size();t+=3)
		{
			unsigned inside{};
			for (size_t k=0;k<3;++k) { if (triangles[t+k]>=vertices) return {}; inside+=member[triangles[t+k]]; }
			if (inside && inside!=3) return {};
			if (inside) ++result.removed;
			else result.retained.insert(result.retained.end(),triangles.begin()+t,triangles.begin()+t+3);
		}
		result.valid=true; return result;
	}
	inline skin_partition partition_skin(std::span<const std::int16_t,8> counts,
		std::span<const std::uint16_t> blend, std::span<const std::uint16_t> triangles,
		unsigned vertices,unsigned bones,unsigned selected)
	{
		if (selected>=bones || selected>=256) return {};
		std::array<bool,256> mask{}; mask[selected]=true;
		return partition_skin(counts,blend,triangles,vertices,bones,mask);
	}
	struct spatial_bone_clip
	{
		std::array<float, 3> origin{};
		std::array<float, 3> dir{};
		float max_along{2.2f};
		std::array<bool, 256> members{};
	};
	// Permissive cut for continuous character body meshes (e.g. removing the
	// body's arms/neck while keeping torso and legs). Any vertex whose weight
	// on selected bones reaches the threshold—or whose weight on a spatial clip
	// subtree reaches the threshold while projecting past max_along—is marked
	// hidden, and any triangle touching a hidden vertex is dropped.
	inline skin_partition partition_skin_permissive(std::span<const std::int16_t,8> counts,
		std::span<const std::uint16_t> blend, std::span<const std::uint16_t> triangles,
		unsigned vertices,unsigned bones,const std::array<bool,256>& selected,
		float weight_threshold = 0.25f,
		std::span<const std::array<float,3>> positions = {},
		std::span<const spatial_bone_clip> clips = {})
	{
		if (!vertices || vertices>65535 || !bones || bones>256 ||
			triangles.empty() || triangles.size()%3 || triangles.size()>65535*3) return {};
		size_t expected{}, vertex_count{};
		for (size_t i=0;i<8;++i) { if (counts[i]<0) return {}; vertex_count+=counts[i]; expected+=counts[i]*(2*i+1); }
		if (vertex_count!=vertices || expected!=blend.size()) return {};
		const bool use_clips = !clips.empty() && positions.size() >= vertices;
		std::vector<bool> member(vertices); size_t at{},vertex{};
		for (size_t extra=0;extra<8;++extra) for (int n=0;n<counts[extra];++n,++vertex)
		{
			const unsigned first_offset=blend[at];
			if (first_offset%64 || first_offset/64>=bones) return {};
			float extra_total=0.f, selected_weight=0.f;
			std::array<float, 4> clip_weights{};
			const size_t clip_count = use_clips ? std::min(clips.size(), clip_weights.size()) : 0;
			for (size_t k=1;k<=extra;++k)
			{
				const unsigned offset=blend[at+2*k-1];
				if (offset%64 || offset/64>=bones) return {};
				const unsigned bone_idx = offset / 64;
				const float w=static_cast<float>(blend[at+2*k])/65535.f;
				extra_total+=w;
				if (selected[bone_idx]) selected_weight+=w;
				for (size_t c=0;c<clip_count;++c)
					if (clips[c].members[bone_idx]) clip_weights[c]+=w;
			}
			const float first_w=std::max(0.f,1.f-extra_total);
			const unsigned first_bone = first_offset / 64;
			if (selected[first_bone]) selected_weight+=first_w;
			for (size_t c=0;c<clip_count;++c)
				if (clips[c].members[first_bone]) clip_weights[c]+=first_w;
			bool hide = selected_weight>=weight_threshold;
			if (!hide && clip_count)
			{
				const auto& p = positions[vertex];
				for (size_t c=0;c<clip_count;++c)
				{
					if (clip_weights[c] < weight_threshold) continue;
					const float along =
						(p[0] - clips[c].origin[0]) * clips[c].dir[0] +
						(p[1] - clips[c].origin[1]) * clips[c].dir[1] +
						(p[2] - clips[c].origin[2]) * clips[c].dir[2];
					if (along > clips[c].max_along) { hide = true; break; }
				}
			}
			member[vertex]=hide;
			at+=2*extra+1;
		}
		skin_partition result; result.retained.reserve(triangles.size());
		for (size_t t=0;t<triangles.size();t+=3)
		{
			bool drop=false;
			for (size_t k=0;k<3;++k)
			{
				if (triangles[t+k]>=vertices) return {};
				if (member[triangles[t+k]]) drop=true;
			}
			if (drop) ++result.removed;
			else result.retained.insert(result.retained.end(),triangles.begin()+t,triangles.begin()+t+3);
		}
		result.valid=true; return result;
	}
	struct skin_packet_plan
	{
		bool valid{}; size_t count{};
		std::array<size_t,512> skinned{};
	};
	// Validate the ENTIRE active SkinSceneDObj stream before writes. This MOD
	// consumer must share the storage module's ABI too: a hardcoded old 4-byte
	// hidden stride rejects 8-byte streams and leaves the gun's magazine visible
	// while the independent magazine drops. Native patch checks cannot catch a
	// mismatched C++ parser. Keep the existing supported rigid-group bound.
	inline skin_packet_plan plan_skin_packets(std::span<const std::byte> bytes,unsigned surfaces) noexcept
	{
		if (!surfaces || surfaces>512 || bytes.empty() || bytes.size()>0x4000) return {};
		skin_packet_plan out; size_t offset{};
		for (unsigned i=0;i<surfaces;++i)
		{
			if (bytes.size()-offset<4) return {};
			std::int32_t header{}; std::memcpy(&header,bytes.data()+offset,4);
			const auto stride=scene_surface_storage::record_bytes(header);
			if (!stride || (header<-3 && -3-static_cast<std::int64_t>(header)>32)) return {};
			if (header>=0) out.skinned[out.count++]=offset;
			if (*stride>bytes.size()-offset) return {};
			offset+=*stride;
		}
		out.valid=offset==bytes.size(); return out;
	}
}
