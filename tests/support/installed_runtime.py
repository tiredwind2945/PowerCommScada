"""Select explicit installed product tools without changing host-process runtime.

The default paths still select the development build. An explicitly supplied
override is never ignored, even when it is empty or unavailable. Service
overrides select their package launchers; capture and migration tools have no
launcher, so their child environment receives that package's bundled runtime.
"""
from __future__ import annotations

import os
from pathlib import Path
from typing import Mapping


EXECUTABLE_OVERRIDES = {
    "scada": "POWERCOMM_TEST_SCADA_EXECUTABLE",
    "forward": "POWERCOMM_TEST_FORWARD_EXECUTABLE",
    "capture": "POWERCOMM_TEST_CAPTURE_EXECUTABLE",
    "migrate": "POWERCOMM_TEST_MIGRATE_EXECUTABLE",
}


def resolve_product_executable(tool: str, default: Path, environ: Mapping[str, str] | None = None) -> Path:
    """Return a build default or a validated, absolute explicit executable."""
    env = os.environ if environ is None else environ
    variable = EXECUTABLE_OVERRIDES[tool]
    if variable not in env:
        return Path(default)
    value = env[variable]
    executable = Path(value)
    if not value or not executable.is_absolute():
        raise RuntimeError(f"{variable} must name an absolute executable path")
    if not executable.is_file() or not os.access(executable, os.X_OK):
        raise RuntimeError(f"{variable} executable is unavailable: {executable}")
    return executable


def product_environment(tool: str, executable: Path,
                        environ: Mapping[str, str] | None = None) -> dict[str, str]:
    """Copy an environment; apply installed libraries only to a product child."""
    env = dict(os.environ if environ is None else environ)
    if EXECUTABLE_OVERRIDES[tool] not in env or tool not in {"capture", "migrate"}:
        return env
    selected = resolve_product_executable(tool, executable, env)
    root = selected.parent.parent
    if selected.parent.name != "bin" or not all((root / name).is_dir() for name in ("lib", "plugins")):
        raise RuntimeError(f"Installed {tool} tool requires sibling package lib/ and plugins/ directories: {selected}")
    env["LD_LIBRARY_PATH"] = str(root / "lib")
    env["QT_PLUGIN_PATH"] = str(root / "plugins")
    return env


def validate_product_overrides(environ: Mapping[str, str] | None = None) -> None:
    """Reject invalid explicit selections before any disposable service starts."""
    env = os.environ if environ is None else environ
    for tool, variable in EXECUTABLE_OVERRIDES.items():
        if variable in env:
            executable = resolve_product_executable(tool, Path(), env)
            product_environment(tool, executable, env)
