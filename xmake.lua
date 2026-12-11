-- biblioteca CommonLibSSE-NG (baixada em lib/commonlibsse-ng)
includes("lib/commonlibsse-ng")

set_project("NoHealthRegen")
set_version("1.0.0")
set_license("MIT")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

target("NoHealthRegen")
    add_rules("commonlibsse-ng.plugin", {
        name = "NoHealthRegen",
        author = "Voce",
        description = "Remove a regeneracao natural de vida do jogador"
    })

    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
