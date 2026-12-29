gsc_tool = {
	source = path.join(dependencies.basePath, "gsc-tool"),
}

function gsc_tool.import()
	links {"xsk-gsc-h1-catalog"}
	gsc_tool.includes()
end

function gsc_tool.includes()
	includedirs {path.join(gsc_tool.source, "include")}
end

function gsc_tool.project()
	-- H1 names/IDs for the host, and the H1 compiler for the mod loader. The linker
	-- takes only what a target uses. The H2 compiler is not part of this build.
	project "xsk-gsc-h1-catalog"
		kind "StaticLib"
		language "C++"
		warnings "Off"
		files {
			path.join(gsc_tool.source, "src/gsc/engine/h1.cpp"),
			path.join(gsc_tool.source, "src/gsc/engine/h1_*.cpp"),
			path.join(gsc_tool.source, "src/gsc/*.cpp"),
			path.join(gsc_tool.source, "src/gsc/common/*.cpp"),
			path.join(gsc_tool.source, "src/utils/*.cpp"),
		}
		gsc_tool.includes()
		zlib.includes()
		filter "action:vs*"
			buildoptions {"/Zc:__cplusplus"}
		filter {}
end

table.insert(dependencies, gsc_tool)
