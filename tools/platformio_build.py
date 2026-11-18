"""Keep OpenVPN's dependencies and compiler options local to this library."""

from pathlib import Path
import runpy

Import("env", "pio_lib_builder")  # PlatformIO / SCons.

root = Path(pio_lib_builder.path)
dependencies = runpy.run_path(str(root / "tools/prepare_dependencies.py"))
cache = Path(env.subst("$PROJECT_LIBDEPS_DIR")).parent / "openvpn-headers"
prepared = dependencies["prepare"](cache)
env.Prepend(CPPPATH=[str(path) for path in dependencies["include_paths"](prepared)])


def build_session_with_rtti(build_env, node):
    # Arduino's Client/Stream classes are built without RTTI by default. Only
    # OpenVPN's implementation needs it; keep the public adapter compatible.
    if Path(node.srcnode().get_path()).name == "esp_openvpn_session.cpp":
        return build_env.Object(node, CCFLAGS=[*build_env.get("CCFLAGS", []), "-frtti"])
    return node


env.AddBuildMiddleware(build_session_with_rtti)
