#!/usr/bin/env python

"""
Build script for the project.

Project is intended to be built using C++17, Qt6 and tools bundled with Qt6 (CMake, Ninja, etc.).
It expects the Qt6 installation to be done either via the official Qt installer or via aqt package
manager.

This script is designed to be cross-platform and should work on Windows, Linux, and macOS.

It handles the build process, including configuration, compilation, testing, and packaging of
the application. The script is designed to be run from the command line and can be integrated
into CI/CD pipelines.
"""

# --------------------------------------------------------------------------------------------------
#
# Imports.
#
# --------------------------------------------------------------------------------------------------
import argparse
import glob
import logging
import os
import pathlib
import plistlib
import re
import shutil
import importlib.util
import subprocess
import sys
import sysconfig
import tempfile
import time
from enum import Enum

from Environment import Architecture, Environment, System
from ProjectVersion import ProjectVersion


# --------------------------------------------------------------------------------------------------
#
# Global variables.
#
# --------------------------------------------------------------------------------------------------
INNO_SETUP_APP_ID = "9E2D4F0C-9E5B-4C6A-9F0C-1E2A3B4C5D6E"
"""
The Inno Setup AppId of the Windows UI installer. It identifies the installation for upgrades and
uninstallation, so it must never change.
"""

INNO_SETUP_DISPLAY_NAME = "sokketter"
"""
The name the Windows UI installation is listed under in Settings -> Apps.
"""


class BuildStage(str, Enum):
    """
    Enum to define the build stages.
    """

    ALL = "ALL"
    CLEAN = "CLEAN"
    CONFIGURE = "CONFIGURE"
    BUILD = "BUILD"
    VERIFY = "VERIFY"
    PACKAGE = "PACKAGE"
    TEST = "TEST"


# --------------------------------------------------------------------------------------------------
#
# Class definition.
#
# --------------------------------------------------------------------------------------------------
class Build:
    """
    Class to handle the build process.
    """

    def __init__(
        self, stages: list[str], qt_version: str, architecture: Architecture
    ) -> None:
        """
        Initialize the build class.
        """
        self.logger = logging.getLogger(__name__)
        self.logger.info("Build class initialized.")

        self.stages = stages
        self.logger.info("Specified stages: %s", self.stages)

        self.system = Environment.get_os()
        self.logger.info("Operating system: %s", self.system.value)

        self.os_version = Environment.get_os_version()
        self.logger.info("Operating system version: %s", self.os_version)

        self.architecture = architecture
        self.logger.info("Target architecture: %s", self.architecture.value)

        self.qt_version = qt_version
        self.logger.info("Target Qt version: %s", self.qt_version)

        (
            self.qt_version,
            self.qt_root_folder,
            self.qt_kit_folder,
            self.qt_cmake_folder,
        ) = self.__resolve_qt6_package()
        self.logger.info("Selected Qt version: %s", self.qt_version)
        self.logger.info("Selected Qt root folder: %s", self.qt_root_folder)
        self.logger.info("Selected Qt kit folder: %s", self.qt_kit_folder)
        self.logger.info("Selected Qt CMake folder: %s", self.qt_cmake_folder)

        self.cmake = self.__get_cmake()
        self.logger.info("Target CMake executable: %s", self.cmake)

        self.compiler = self.__get_cpp_compiler()
        self.logger.info("Target C++ compiler: %s", self.compiler)

        self.windows_msvc_env_script: str | None = None
        if self.system == System.WINDOWS:
            self.windows_msvc_env_script = self.__resolve_windows_msvc_env_script()
            if self.windows_msvc_env_script:
                self.logger.info(
                    "Visual Studio developer environment script: %s",
                    self.windows_msvc_env_script,
                )
            else:
                raise RuntimeError("Visual Studio environment script is not available.")

        self.version = ProjectVersion().get()
        self.logger.info("Project version: %s", self.version)

        self.workspace = os.environ.get(
            "GITHUB_WORKSPACE", os.path.dirname(os.path.abspath(__file__))
        )
        self.logger.info("Workspace: %s", self.workspace)

        self.temp_build_output_dir = os.path.join(self.workspace, "build")
        self.logger.info("Temp build output directory: %s", self.temp_build_output_dir)

        self.temp_binary_output_dir = self.__construct_binary_output_dir(self.workspace)
        self.logger.info(
            "Temp binary output directory: %s", self.temp_binary_output_dir
        )

        self.python_tests_possible: bool | None = None

        self.results_output_dir = os.path.join(self.workspace, "results")
        self.logger.info("Results output directory: %s", self.results_output_dir)
        os.makedirs(self.results_output_dir, exist_ok=True)

    def __get_cmake(self) -> str:
        """
        Get the CMake executable from the environment variable.
        """
        executable_name = "cmake.exe" if self.system == System.WINDOWS else "cmake"

        qt_tools_dir = pathlib.Path(self.qt_root_folder) / "Tools"
        qt_cmake_glob_pattern = os.path.join("CMake*", "**", "bin", executable_name)
        qt_cmake_candidates = list(qt_tools_dir.rglob(qt_cmake_glob_pattern))

        for candidate in qt_cmake_candidates:
            self.logger.info("Found CMake candidate: %s", candidate.resolve())
            if candidate.exists():
                return str(candidate)

        raise EnvironmentError("CMake executable not found")

    def __get_cpp_compiler(self) -> str:
        """
        Get the C++ compiler from the environment variable.
        """
        compiler = ""

        if self.system == System.WINDOWS:
            compiler = "cl"
        elif self.system == System.MACOS:
            compiler = "clang++"
        elif self.system == System.LINUX:
            compiler = "g++"
        else:
            self.logger.error("Unsupported platform: %s", self.system)
            raise EnvironmentError("Unsupported platform")

        return compiler

    def __construct_binary_output_dir(self, workspace: str) -> str:
        """
        Get the binary output directory based on the platform.
        """
        return os.path.join(
            workspace,
            "bin",
            f"{self.system.value}_{self.architecture.value}",
            "Release",
        )

    def __get_debian_architecture(self) -> str:
        """
        Get the Debian package architecture name for the current platform.
        """
        if self.architecture == Architecture.X86_64:
            return "amd64"

        if self.architecture == Architecture.ARM64:
            return "arm64"

        raise EnvironmentError(
            f"Unsupported Debian package architecture: {self.architecture.value}"
        )

    def __get_linuxdeployqt_architecture(self) -> str:
        """
        Get the linuxdeployqt continuous release architecture token for the current platform.
        """
        if self.architecture == Architecture.X86_64:
            return "x86_64"

        if self.architecture == Architecture.ARM64:
            return "aarch64"

        raise EnvironmentError(
            f"Unsupported linuxdeployqt architecture: {self.architecture.value}"
        )

    def __resolve_qt6_package(self) -> tuple[str, str, str, str]:
        """
        Find the Qt6 package matching the requested version and target architecture.
        """

        version_pattern = re.compile(r"^(\d+)\.(\d+)(?:\.(\d+))?$")

        def has_qt6_config(path: pathlib.Path) -> bool:
            return (path / "Qt6Config.cmake").exists() or (
                path / "qt6-config.cmake"
            ).exists()

        def get_qt_version(path: pathlib.Path) -> tuple[int, int, int] | None:
            for parent in [path, *path.parents]:
                match = version_pattern.fullmatch(parent.name)
                if match:
                    return (
                        int(match.group(1)),
                        int(match.group(2)),
                        int(match.group(3) or 0),
                    )

            config_version = path / "Qt6ConfigVersion.cmake"
            if not config_version.exists():
                config_version = path / "qt6-config-version.cmake"

            if config_version.exists():
                contents = config_version.read_text(encoding="utf-8", errors="ignore")
                match = re.search(
                    r"PACKAGE_VERSION\s+\"(\d+)\.(\d+)(?:\.(\d+))?\"", contents
                )
                if match:
                    return (
                        int(match.group(1)),
                        int(match.group(2)),
                        int(match.group(3) or 0),
                    )

            return None

        def qt6_dirs_from_prefix(prefix: pathlib.Path) -> list[pathlib.Path]:
            return [prefix, prefix / "lib" / "cmake" / "Qt6"]

        def is_qt_dir_arch_compatible(path: pathlib.Path) -> bool:
            if self.system != System.WINDOWS:
                return True

            normalized = str(path).lower()

            if self.architecture == Architecture.X86_64:
                return "arm64" not in normalized

            if self.architecture == Architecture.ARM64:
                return "arm64" in normalized

            return True

        user_profile = os.environ.get("USERPROFILE", "")

        candidates: list[pathlib.Path] = []
        qt6_dir = os.environ.get("Qt6_DIR") or os.environ.get("QT6_DIR")
        if qt6_dir:
            candidates.append(pathlib.Path(qt6_dir).expanduser().resolve())

        qt_root_dir = os.environ.get("QT_ROOT_DIR")
        if qt_root_dir:
            candidates.extend(
                qt6_dirs_from_prefix(pathlib.Path(qt_root_dir).expanduser().resolve())
            )

        cmake_prefix_path = os.environ.get("CMAKE_PREFIX_PATH", "")
        for prefix in cmake_prefix_path.split(os.pathsep):
            if prefix:
                candidates.extend(
                    qt6_dirs_from_prefix(pathlib.Path(prefix).expanduser().resolve())
                )

        home_dir = os.environ.get("HOME", "")

        if self.system == System.MACOS:
            patterns = [
                os.path.join(home_dir, "Qt", "*", "macos", "lib", "cmake", "Qt6"),
            ]
        elif self.system == System.WINDOWS:
            patterns = [
                os.path.join("C:\\Qt", "*", "msvc*", "lib", "cmake", "Qt6"),
                os.path.join("C:\\Qt", "*", "mingw*", "lib", "cmake", "Qt6"),
                os.path.join(user_profile, "Qt", "*", "msvc*", "lib", "cmake", "Qt6"),
                os.path.join(user_profile, "Qt", "*", "mingw*", "lib", "cmake", "Qt6"),
            ]
        elif self.system == System.LINUX:
            patterns = [
                os.path.join(home_dir, "Qt", "*", "gcc_64", "lib", "cmake", "Qt6"),
                os.path.join(
                    home_dir, "Qt", "*", "linux_gcc_64", "lib", "cmake", "Qt6"
                ),
                os.path.join("/opt", "Qt", "*", "gcc_64", "lib", "cmake", "Qt6"),
                os.path.join("/usr", "lib", "*", "cmake", "Qt6"),
                os.path.join("/usr", "lib", "cmake", "Qt6"),
                os.path.join("/usr", "local", "lib", "cmake", "Qt6"),
            ]
        else:
            patterns = []

        for pattern in patterns:
            for match in sorted(glob.glob(pattern), reverse=True):
                candidates.append(pathlib.Path(match).resolve())

        packages: list[tuple[tuple[int, int, int], pathlib.Path]] = []
        seen: set[pathlib.Path] = set()
        for candidate in candidates:
            if candidate in seen or not has_qt6_config(candidate):
                continue
            
            seen.add(candidate)
            if not is_qt_dir_arch_compatible(candidate):
                continue

            version = get_qt_version(candidate)
            if version is not None:
                packages.append((version, candidate))

        requested_match = version_pattern.fullmatch(self.qt_version)
        if self.qt_version == "latest":
            matching_packages = packages
        elif requested_match:
            requested_version = tuple(
                int(component or 0) for component in requested_match.groups()
            )
            if requested_match.group(3) is None:
                matching_packages = [
                    (version, path)
                    for version, path in packages
                    if version[:2] == requested_version[:2]
                ]
            else:
                matching_packages = [
                    (version, path)
                    for version, path in packages
                    if version == requested_version
                ]
        else:
            matching_packages = []

        if matching_packages:
            selected_version, selected_folder = max(
                matching_packages, key=lambda package: package[0]
            )
            return (
                ".".join(str(component) for component in selected_version),
                str(selected_folder.parent.parent.parent.parent.parent),
                str(selected_folder.parent.parent.parent),
                str(selected_folder),
            )

        raise EnvironmentError(
            f"No suitable Qt6 package found for version '{self.qt_version}' and "
            f"architecture '{self.architecture.value}'."
        )

    def __resolve_qt_tool(self, tool_name: str) -> str:
        """
        Resolve Qt deployment tools (e.g. macdeployqt, windeployqt) to an executable path.
        """
        executable_name = tool_name
        if self.system == System.WINDOWS and not tool_name.endswith(".exe"):
            executable_name = f"{tool_name}.exe"

        candidate = pathlib.Path(self.qt_kit_folder) / "bin" / executable_name
        if candidate.exists():
            return str(candidate)

        raise FileNotFoundError(
            f"Could not find '{tool_name}'. Add Qt's bin directory to PATH or set Qt6_DIR/QT6_DIR."
        )

    def __msvc_arch_token(self) -> str:
        """
        Map the detected architecture to the token MSVC dev environment scripts expect.
        """
        if self.architecture == Architecture.ARM64:
            return "arm64"

        return "x64"

    def __resolve_windows_msvc_env_script(self) -> str | None:
        """
        Resolve a Visual Studio developer environment batch script path.
        """
        arch_token = self.__msvc_arch_token()

        vswhere = os.path.join(
            os.environ.get("ProgramFiles(x86)", "C:\\Program Files (x86)"),
            "Microsoft Visual Studio",
            "Installer",
            "vswhere.exe",
        )

        if os.path.exists(vswhere):
            script_patterns = [
                "Common7\\Tools\\VsDevCmd.bat",
                f"VC\\Auxiliary\\Build\\vcvars{arch_token}.bat",
                "VC\\Auxiliary\\Build\\vcvarsall.bat",
            ]

            required_component = (
                "Microsoft.VisualStudio.Component.VC.Tools.ARM64"
                if arch_token == "arm64"
                else "Microsoft.VisualStudio.Component.VC.Tools.x86.x64"
            )

            for pattern in script_patterns:
                result = subprocess.run(
                    [
                        vswhere,
                        "-latest",
                        "-products",
                        "*",
                        "-requires",
                        required_component,
                        "-find",
                        pattern,
                    ],
                    check=False,
                    capture_output=True,
                    text=True,
                )

                candidate = result.stdout.strip()
                if candidate and os.path.exists(candidate):
                    return candidate

        fallback_roots = [
            os.path.join(
                "C:\\Program Files",
                "Microsoft Visual Studio",
                "2022",
                "Community",
            ),
            os.path.join(
                "C:\\Program Files",
                "Microsoft Visual Studio",
                "2022",
                "BuildTools",
            ),
        ]

        fallback_paths = [
            os.path.join("Common7", "Tools", "VsDevCmd.bat"),
            os.path.join("VC", "Auxiliary", "Build", f"vcvars{arch_token}.bat"),
            os.path.join("VC", "Auxiliary", "Build", "vcvarsall.bat"),
        ]

        for root in fallback_roots:
            for rel_path in fallback_paths:
                candidate = os.path.join(root, rel_path)
                if os.path.exists(candidate):
                    return candidate

        return None

    def __get_windows_msvc_environment(self) -> dict[str, str]:
        """
        Capture the environment initialized by the Visual Studio developer command file.
        """
        if self.windows_msvc_env_script is None:
            raise RuntimeError("Visual Studio environment script is not available.")

        arch_token = self.__msvc_arch_token()

        script_name = os.path.basename(self.windows_msvc_env_script).lower()
        capture_environment = os.environ.copy()
        capture_environment["SOKKETTER_MSVC_ENV_SCRIPT"] = self.windows_msvc_env_script
        if script_name == "vsdevcmd.bat":
            vcvars_call = (
                'call "%SOKKETTER_MSVC_ENV_SCRIPT%" '
                f"-arch={arch_token} -host_arch={arch_token} >nul"
            )
        elif script_name == "vcvarsall.bat":
            vcvars_call = 'call "%SOKKETTER_MSVC_ENV_SCRIPT%" ' f"{arch_token} >nul"
        else:
            vcvars_call = 'call "%SOKKETTER_MSVC_ENV_SCRIPT%" >nul'

        # Keep the original command out of the batch file. list2cmdline() quotes for
        # CreateProcess, but does not escape metacharacters interpreted by cmd.exe.
        wrapper_content = (
            "@echo off\n"
            f"{vcvars_call}\n"
            "if errorlevel 1 exit /b %errorlevel%\n"
            "set\n"
        )

        with tempfile.NamedTemporaryFile(
            mode="w", suffix=".cmd", delete=False, encoding="utf-8"
        ) as wrapper_file:
            wrapper_file.write(wrapper_content)
            wrapper_path = wrapper_file.name

        try:
            result = subprocess.run(
                [
                    "cmd.exe",
                    "/d",
                    "/c",
                    "call",
                    wrapper_path,
                ],
                check=True,
                capture_output=True,
                text=True,
                env={
                    **capture_environment,
                },
            )
        finally:
            if os.path.exists(wrapper_path):
                os.remove(wrapper_path)

        environment = os.environ.copy()
        for line in result.stdout.splitlines():
            name, separator, value = line.partition("=")
            if separator:
                environment[name] = value

        return environment

    def __execute_command(
        self,
        cmake_command,
        cwd: str | None = None,
        extra_environment: dict[str, str] | None = None,
    ):
        try:
            command_to_run = cmake_command
            command_environment = None

            if (
                self.system == System.WINDOWS
                and isinstance(command_to_run, list)
                and self.windows_msvc_env_script is not None
            ):
                command_environment = self.__get_windows_msvc_environment()

            if extra_environment:
                if command_environment is None:
                    command_environment = os.environ.copy()
                command_environment.update(extra_environment)

            self.logger.info(
                "Executing command: %s",
                (
                    " ".join(command_to_run)
                    if isinstance(command_to_run, list)
                    else command_to_run
                ),
            )

            with subprocess.Popen(
                command_to_run,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                cwd=cwd,
                env=command_environment,
                shell=False,
            ) as process:
                if process.stdout is not None:
                    for line in process.stdout:
                        self.logger.info(line.rstrip())

                process.wait()
                if process.returncode != 0:
                    raise subprocess.CalledProcessError(
                        process.returncode, command_to_run
                    )

        except FileNotFoundError as e:
            self.logger.error("Command executable not found: %s", e)
            raise

        except subprocess.CalledProcessError as e:
            self.logger.error("Command failed with error:\n%s", e.stderr)
            raise

    def __get_cached_cmake_generator(self, build_dir: str) -> str | None:
        """
        Read the CMake generator recorded in CMakeCache.txt, if available.
        """
        cache_file = os.path.join(build_dir, "CMakeCache.txt")
        if not os.path.exists(cache_file):
            return None

        with open(cache_file, mode="r", encoding="utf-8", errors="ignore") as file:
            for line in file:
                if line.startswith("CMAKE_GENERATOR:INTERNAL="):
                    return line.strip().split("=", maxsplit=1)[1]

        return None

    def __reset_cmake_cache(self, build_dir: str) -> None:
        """
        Remove CMake cache artifacts to allow reconfiguring with a different generator.
        """
        cache_file = os.path.join(build_dir, "CMakeCache.txt")
        cache_dir = os.path.join(build_dir, "CMakeFiles")

        if os.path.exists(cache_file):
            os.remove(cache_file)

        if os.path.exists(cache_dir):
            shutil.rmtree(cache_dir)

    def __get_cmake_generator(self):
        ninja_executable = "ninja.exe" if self.system == System.WINDOWS else "ninja"
        ninja_filepath = os.path.join(
            self.qt_root_folder, "Tools", "Ninja", ninja_executable
        )
        desired_generator = "Ninja"

        if os.path.exists(ninja_filepath):
            self.logger.info(
                "Using Ninja generator because Ninja is available at: %s",
                ninja_filepath,
            )
            os.environ["PATH"] = os.pathsep.join(
                [os.path.dirname(ninja_filepath), os.environ.get("PATH", "")]
            )
            desired_generator = "Ninja"
        else:
            self.logger.info(
                "Ninja not found at: %s!",
                ninja_filepath,
            )
            raise EnvironmentError(
                "Ninja build system is required but not found. Please ensure Ninja is installed and available in the PATH."
            )

        cached_generator = self.__get_cached_cmake_generator(self.temp_build_output_dir)
        if cached_generator and cached_generator != desired_generator:
            self.logger.info(
                "Switching CMake generator from '%s' to '%s'. Clearing stale cache.",
                cached_generator,
                desired_generator,
            )

            self.__reset_cmake_cache(self.temp_build_output_dir)

            deps_dir = os.path.join(self.temp_build_output_dir, "_deps")
            if os.path.exists(deps_dir):
                shutil.rmtree(deps_dir)

        return desired_generator

    def __remove_directory(self, directory: str) -> None:
        """
        Remove a directory, retrying transient Windows races with indexers.
        """
        retry_count = 5
        retry_delay_seconds = 0.5

        for attempt in range(retry_count):
            try:
                shutil.rmtree(directory)
                return
            except OSError:
                if attempt == retry_count - 1:
                    raise

                self.logger.warning(
                    "Directory removal was interrupted; retrying: %s",
                    directory,
                )
                time.sleep(retry_delay_seconds)

    def __configure_finder(self, mount_point: pathlib.Path):
        window_left = 100
        window_top = 100
        window_width = 660
        window_height = 432
        icon_center_y = window_height // 2 - 16
        icon_vertical_offset = 76
        app_column_x = 185
        applications_column_x = 475

        script = f"""
        tell application "Finder"
            tell disk "{mount_point.name}"
                open

                set current view of container window to icon view
                set toolbar visible of container window to false
                set statusbar visible of container window to false

                tell icon view options of container window
                    set icon size to 64
                    set arrangement to not arranged
                    set text size to 12
                    set shows item info to false
                    set shows icon preview to true
                end tell
                set background picture of icon view options of container window to file ".background:background.tiff"

                set bounds of container window to {{{window_left}, {window_top}, {window_left + window_width}, {window_top + window_height}}}

                set position of item "sokketter.app" to {{{app_column_x}, {icon_center_y - icon_vertical_offset}}}
                set position of item "sokketter-cli" to {{{app_column_x}, {icon_center_y + icon_vertical_offset}}}
                set position of item "Applications" to {{{applications_column_x}, {icon_center_y}}}

                close
                open
                update without registering applications
                delay 2
                close
            end tell
        end tell
        """

        subprocess.run(
            ["osascript", "-e", script],
            check=True,
        )

    def __detach_volume(self, mount_point: pathlib.Path) -> None:
        """
        Detach a mounted DMG volume, retrying and forcing detach if it is still busy
        (e.g. Finder hasn't released its handle on the volume yet). A prior attempt
        may still succeed asynchronously even after reporting "Resource busy", so the
        mount point is checked before each further attempt to avoid spurious
        "No such file or directory" failures on an already-detached volume.
        """
        if not mount_point.exists():
            return

        try:
            self.__run_hdiutil_with_retry(
                ["hdiutil", "detach", str(mount_point)],
                max_attempts=4,
                capture_output=True,
                text=True,
                stop_when=lambda: not mount_point.exists(),
            )
        except subprocess.CalledProcessError:
            if not mount_point.exists():
                return

            self.__run_hdiutil_with_retry(
                ["hdiutil", "detach", "-force", str(mount_point)],
                max_attempts=1,
                capture_output=True,
                text=True,
            )

    def __is_image_attached(self, image: pathlib.Path) -> bool:
        """
        Tell whether hdiutil still lists the disk image as attached. Unmounting the
        volume is not enough: the image can stay attached as a device after its
        mount point is gone, and hdiutil convert then fails with "Resource
        temporarily unavailable".
        """
        result = subprocess.run(
            ["hdiutil", "info", "-plist"],
            check=False,
            capture_output=True,
        )
        if result.returncode != 0:
            # Can't tell; assume it is attached so that callers keep detaching.
            return True

        try:
            info = plistlib.loads(result.stdout)
        except Exception:
            return True

        target = image.resolve()
        for entry in info.get("images", []):
            image_path = entry.get("image-path")
            if image_path and pathlib.Path(image_path).resolve() == target:
                return True

        return False

    def __detach_image(self, device: str, image: pathlib.Path) -> None:
        """
        Detach the disk image attached as the given whole-disk device, forcing the
        detach if it stays busy, and wait until hdiutil no longer lists the image.
        Detaching the device rather than the mount point also releases the image
        when the volume was already unmounted.
        """
        if not self.__is_image_attached(image):
            return

        try:
            self.__run_hdiutil_with_retry(
                ["hdiutil", "detach", device],
                max_attempts=4,
                capture_output=True,
                text=True,
                stop_when=lambda: not self.__is_image_attached(image),
            )
        except subprocess.CalledProcessError:
            if self.__is_image_attached(image):
                self.__run_hdiutil_with_retry(
                    ["hdiutil", "detach", "-force", device],
                    max_attempts=3,
                    capture_output=True,
                    text=True,
                    stop_when=lambda: not self.__is_image_attached(image),
                )

        deadline = time.monotonic() + 30
        while self.__is_image_attached(image):
            if time.monotonic() > deadline:
                raise RuntimeError(f"Disk image is still attached: {image}")
            time.sleep(1)

    def __stop_xprotect(self) -> None:
        """
        On GitHub Actions macOS runners, stop XProtect before working with disk
        images: it scans freshly written images and keeps them locked, which makes
        hdiutil fail with "Resource busy" or "Resource temporarily unavailable"
        (see actions/runner-images#7522). It is never touched on a developer's
        machine.
        """
        if os.environ.get("GITHUB_ACTIONS") != "true":
            return

        subprocess.run(
            ["sudo", "-n", "pkill", "-9", "XProtect"],
            check=False,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            result = subprocess.run(
                ["pgrep", "XProtect"],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            if result.returncode != 0:
                return
            time.sleep(3)

        self.logger.warning("XProtect is still running; hdiutil may fail.")

    def __run_hdiutil_with_retry(
        self,
        command: list[str],
        max_attempts: int = 5,
        stop_when=None,
        **kwargs,
    ) -> subprocess.CompletedProcess:
        """
        Run an hdiutil command, retrying on transient "Resource busy" failures
        (disk arbitration can briefly hold a lock on shared CI runners).
        If stop_when is given and returns True after a failed attempt, the
        command's goal was reached anyway and its result is returned as is.
        """
        for attempt in range(1, max_attempts + 1):
            result = subprocess.run(command, check=False, **kwargs)
            if result.returncode == 0:
                return result

            if stop_when is not None and stop_when():
                return result

            stderr = getattr(result, "stderr", None) or ""
            if isinstance(stderr, bytes):
                stderr = stderr.decode(errors="replace")
            self.logger.warning(
                "hdiutil command failed (attempt %d/%d): %s",
                attempt,
                max_attempts,
                stderr.strip(),
            )

            if attempt == max_attempts:
                raise subprocess.CalledProcessError(result.returncode, command)

            time.sleep(min(3 * attempt, 30))

        raise RuntimeError("Unreachable")

    def __convert_dmg(self, source: pathlib.Path, output: pathlib.Path, max_attempts: int):
        self.__run_hdiutil_with_retry(
            [
                "hdiutil",
                "convert",
                str(source),
                "-format",
                "UDZO",
                "-imagekey",
                "zlib-level=9",
                "-ov",
                "-o",
                str(output),
            ],
            max_attempts=max_attempts,
            capture_output=True,
            text=True,
        )

    def __create_dmg(self, app_path: str, cli_path: str, output_path: str):
        app = pathlib.Path(app_path).resolve()
        output = pathlib.Path(output_path).resolve()

        # Detach any leftover volume from a previous failed run before starting.
        stale_mount_point = pathlib.Path("/Volumes/sokketter")
        if stale_mount_point.exists():
            self.__detach_volume(stale_mount_point)

        self.__stop_xprotect()

        with tempfile.TemporaryDirectory() as tmp:
            staging = pathlib.Path(tmp) / "sokketter"
            staging.mkdir()

            # Prevent Spotlight from indexing the mounted volume; mdworker locking
            # a just-unmounted image is a common cause of hdiutil convert failing
            # with "Resource temporarily unavailable" on macOS CI runners.
            (staging / ".metadata_never_index").touch()

            # Copy the application keeping the framework symlinks: following them
            # would duplicate the Qt frameworks and break the bundle signature.
            shutil.copytree(app, staging / app.name, symlinks=True)
            shutil.copy(cli_path, staging / pathlib.Path(cli_path).name)

            # Applications symlink
            (staging / "Applications").symlink_to("/Applications")

            # Hidden folder holding the Finder background image
            background_dir = staging / ".background"
            background_dir.mkdir()
            shutil.copy(
                os.path.join(self.workspace, "sokketter-ui", "background.tiff"),
                background_dir / "background.tiff",
            )

            # Create read/write DMG first
            rw_dmg = pathlib.Path(tmp) / "sokketter-rw.dmg"

            self.__run_hdiutil_with_retry(
                [
                    "hdiutil",
                    "create",
                    "-volname",
                    "sokketter",
                    "-srcfolder",
                    str(staging),
                    "-ov",
                    "-format",
                    "UDRW",
                    str(rw_dmg),
                ],
                capture_output=True,
                text=True,
            )

            # Mount it
            result = self.__run_hdiutil_with_retry(
                [
                    "hdiutil",
                    "attach",
                    "-readwrite",
                    "-noverify",
                    "-noautoopen",
                    "-plist",
                    str(rw_dmg),
                ],
                capture_output=True,
            )

            # Find the mounted volume and the whole-disk device it lives on: the
            # device is what gets detached, so the image is released even if the
            # volume was unmounted already.
            attach_info = plistlib.loads(result.stdout[result.stdout.find(b"<?xml") :])
            entities = attach_info.get("system-entities", [])
            mount_point = None
            for entity in entities:
                if "mount-point" in entity:
                    mount_point = pathlib.Path(entity["mount-point"])
                    break

            devices = [entity["dev-entry"] for entity in entities if "dev-entry" in entity]
            device = min(devices, key=len) if devices else None

            if not mount_point or not device:
                raise RuntimeError("Could not find mounted DMG")

            # Belt-and-braces: also disable indexing directly on the mounted volume.
            subprocess.run(["mdutil", "-i", "off", str(mount_point)], check=False)

            try:
                self.__configure_finder(mount_point)

                # Give Finder a moment to fully release the volume before detaching.
                time.sleep(2)

                # Unmount and detach the image itself, not only its volume.
                self.__detach_image(device, rw_dmg)

                # XProtect may have started scanning the image again meanwhile.
                self.__stop_xprotect()

                # Compress to final DMG. If the image stays locked, convert a fresh
                # copy of it instead: whatever holds the lock holds it on the
                # original file only.
                try:
                    self.__convert_dmg(rw_dmg, output, max_attempts=5)
                except subprocess.CalledProcessError:
                    self.logger.warning("Converting a fresh copy of the read/write DMG.")
                    rw_dmg_copy = pathlib.Path(tmp) / "sokketter-rw-copy.dmg"
                    shutil.copyfile(rw_dmg, rw_dmg_copy)
                    self.__stop_xprotect()
                    self.__convert_dmg(rw_dmg_copy, output, max_attempts=5)

            finally:
                # Best effort cleanup if something failed; never raise from here.
                if self.__is_image_attached(rw_dmg):
                    subprocess.run(
                        ["hdiutil", "detach", "-force", device],
                        check=False,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                    )

    def __clean(self) -> None:
        """
        Clean the build and output directories.
        """
        self.logger.info("Cleaning build and output directories.")

        if os.path.exists(self.temp_build_output_dir):
            self.__remove_directory(self.temp_build_output_dir)
            self.logger.info(
                "Removed temporary build output directory: %s",
                self.temp_build_output_dir,
            )

        if os.path.exists(self.temp_binary_output_dir):
            self.__remove_directory(self.temp_binary_output_dir)
            self.logger.info(
                "Removed temporary binary output directory: %s",
                self.temp_binary_output_dir,
            )

        if os.path.exists(self.results_output_dir):
            self.__remove_directory(self.results_output_dir)
            self.logger.info(
                "Removed results output directory: %s", self.results_output_dir
            )

    def __configure(self) -> None:
        """
        Configure the project using CMake.
        """
        self.logger.info("Starting the CMake configuration.")

        cmake_command = [
            self.cmake,
            "-S",
            self.workspace,
            "-B",
            self.temp_build_output_dir,
            "-DCMAKE_BUILD_TYPE=Release",
            "-DIS_COMPILING_STATIC=true",
            "-DIS_COMPILING_SHARED=false",
            f"-DSOKKETTER_TARGET_ARCHITECTURE:STRING={self.architecture.value}",
            f"-DQt6_DIR={self.qt_cmake_folder}",
        ]

        if self.system == System.WINDOWS:
            cmake_generator = os.environ.get("CMAKE_GENERATOR")
            if not cmake_generator:
                desired_generator = self.__get_cmake_generator()

                cmake_command.extend(["-G", desired_generator])

                if "Visual Studio" in desired_generator:
                    if self.architecture == Architecture.X86_64:
                        cmake_command.extend(["-A", "x64"])
                    elif self.architecture == Architecture.ARM64:
                        cmake_command.extend(["-A", "ARM64"])

            # Do not force CMAKE_CXX_COMPILER on Windows; Visual Studio generators
            # resolve MSVC correctly even when cl.exe is not on PATH.
            cmake_command.extend(["-U", "CMAKE_CXX_COMPILER"])
        else:
            cmake_command.append(f"-DCMAKE_CXX_COMPILER={self.compiler}")
            cmake_command.append("-DCMAKE_GENERATOR:STRING=Ninja")

        cmake_prefix_path = os.environ.get("CMAKE_PREFIX_PATH")
        if cmake_prefix_path:
            merged_prefix_path = os.pathsep.join(
                [str(self.qt_kit_folder), cmake_prefix_path]
            )
            cmake_command.append(f"-DCMAKE_PREFIX_PATH={merged_prefix_path}")
        else:
            cmake_command.append(f"-DCMAKE_PREFIX_PATH={self.qt_kit_folder}")

        if BuildStage.TEST.value in self.stages:
            cmake_command.append("-DSOKKETTER_ENABLE_TESTING=true")

            if self.__check_python_test_prerequisites():
                cmake_command.append("-DSOKKETTER_BUILD_PYTHON=ON")
                cmake_command.append(f"-DPython_EXECUTABLE={sys.executable}")

        self.__execute_command(cmake_command)

        self.logger.info("CMake configuration completed successfully.")

    def __build(self) -> None:
        """
        Build the project using CMake.
        """
        self.logger.info("Starting the build process.")

        build_command = [
            self.cmake,
            "--build",
            self.temp_build_output_dir,
            "--config",
            "Release",
            "-j",
        ]
        self.__execute_command(build_command)

        self.logger.info("Build completed successfully.")

    def __verify_build(self) -> None:
        """
        Verify that the build was successful.
        """
        if not os.path.exists(self.temp_binary_output_dir):
            self.logger.error(
                "Build output directory does not exist: %s", self.temp_binary_output_dir
            )
            raise FileNotFoundError("Build output directory does not exist.")

        bin_folder = os.path.join(self.temp_binary_output_dir, "bin")
        if not os.path.exists(bin_folder):
            self.logger.error("Binary output directory does not exist: %s", bin_folder)
            raise FileNotFoundError("Binary output directory does not exist.")

        libs_folder = os.path.join(self.temp_binary_output_dir, "libs")
        if not os.path.exists(libs_folder):
            self.logger.error(
                "Library output directory does not exist: %s", libs_folder
            )
            raise FileNotFoundError("Library output directory does not exist.")

        include_folder = os.path.join(self.temp_binary_output_dir, "include")
        if not os.path.exists(include_folder):
            self.logger.error(
                "Include output directory does not exist: %s", include_folder
            )
            raise FileNotFoundError("Include output directory does not exist.")

        bin_files = glob.glob(os.path.join(bin_folder, "*"))
        if not bin_files:
            self.logger.error("No binary files found in bin directory: %s", bin_folder)
            raise FileNotFoundError("No binary files found in bin directory.")

        include_files = glob.glob(os.path.join(include_folder, "*.h"))
        if not include_files:
            self.logger.error(
                "No header files found in include directory: %s", include_folder
            )
            raise FileNotFoundError("No header files found in include directory.")

        lib_files = glob.glob(os.path.join(libs_folder, "*.a")) + glob.glob(
            os.path.join(libs_folder, "*.lib")
        )
        if not lib_files:
            self.logger.error(
                "No library files found in libs directory: %s", libs_folder
            )
            raise FileNotFoundError("No library files found in libs directory.")

        self.logger.info("Build verification completed successfully.")

    def __are_python_tests_required(self) -> bool:
        """
        Tell whether missing Python tests fail the build (set by CI) instead of being skipped.
        """
        return os.environ.get("SOKKETTER_REQUIRE_PYTHON_TESTS") == "1"

    def __skip_python_tests(self, reason: str) -> None:
        """
        Skip the Python module and its tests with a warning, or fail if they are required.
        """
        if self.__are_python_tests_required():
            raise RuntimeError(
                f"Python tests are required (SOKKETTER_REQUIRE_PYTHON_TESTS=1), but {reason}."
            )

        self.logger.warning("Skipping the Python module and its tests: %s.", reason)

    def __check_python_test_prerequisites(self) -> bool:
        """
        Check, once per run, that the Python running Build.py can build the native module and run
        its tests.
        """
        if self.python_tests_possible is None:
            self.python_tests_possible = self.__find_python_test_prerequisites()

        return self.python_tests_possible

    def __find_python_test_prerequisites(self) -> bool:
        """
        Look for Python's headers, its import library on Windows, and pytest.
        """
        include_folder = sysconfig.get_paths().get("include", "")
        if not os.path.isfile(os.path.join(include_folder, "Python.h")):
            self.__skip_python_tests(f"Python.h was not found in '{include_folder}'")
            return False

        if self.system == System.WINDOWS:
            import_library = os.path.join(
                sys.base_prefix,
                "libs",
                f"python{sys.version_info.major}{sys.version_info.minor}.lib",
            )
            if not os.path.isfile(import_library):
                self.__skip_python_tests(f"'{import_library}' was not found")
                return False

        if importlib.util.find_spec("pytest") is None:
            self.__skip_python_tests(
                f"pytest is not installed for {sys.executable} (pip install pytest)"
            )
            return False

        self.logger.info("Building the Python module for %s.", sys.executable)
        return True

    def __test_python(self) -> None:
        """
        Run the Python package's tests against the package built next to the binaries.
        """
        if not self.__check_python_test_prerequisites():
            return

        python_output_dir = os.path.join(self.temp_binary_output_dir, "python")
        native_modules = glob.glob(
            os.path.join(python_output_dir, "sokketter", "_sokketter*")
        )
        if not native_modules:
            self.__skip_python_tests(
                f"no native module was built in '{python_output_dir}'"
            )
            return

        test_command = [
            sys.executable,
            "-m",
            "pytest",
            os.path.join(self.workspace, "python", "tests"),
            "-p",
            "no:cacheprovider",
        ]
        self.__execute_command(
            test_command,
            cwd=self.workspace,
            extra_environment={"PYTHONPATH": python_output_dir},
        )

    def __test(self) -> None:
        # Every discovered test runs in its own process with its own storage folder and port, so
        # the tests can run in parallel; most take well under a second, while the few that wait
        # out a real device search take tens of seconds and now overlap the rest.
        test_command = [
            "ctest",
            "--test-dir",
            "build",
            "--output-on-failure",
            "-j",
            str(os.cpu_count() or 1),
        ]
        self.__execute_command(test_command)

        self.__test_python()

    def __package_library(self) -> None:
        """
        Package the built library files.
        """
        self.logger.info("Starting the packaging of library files.")

        sokketter_lib_folder = os.path.join(self.results_output_dir, "libsokketter")
        if os.path.exists(sokketter_lib_folder):
            shutil.rmtree(sokketter_lib_folder)

        os.makedirs(sokketter_lib_folder)

        shutil.copytree(
            os.path.join(self.temp_binary_output_dir, "libs"),
            os.path.join(sokketter_lib_folder, "libs"),
        )

        shutil.copytree(
            os.path.join(self.temp_binary_output_dir, "include"),
            os.path.join(sokketter_lib_folder, "include"),
        )

        self.logger.info("Library files packaged successfully.")

    def __package_cli(self) -> None:
        """
        Package the CLI files.
        """
        self.logger.info("Starting the packaging of CLI files.")

        sokketter_cli_folder = os.path.join(self.results_output_dir, "sokketter-cli")
        if os.path.exists(sokketter_cli_folder):
            shutil.rmtree(sokketter_cli_folder)

        os.makedirs(sokketter_cli_folder)

        sokketter_cli_zip_folder = os.path.join(
            self.temp_binary_output_dir, "sokketter-cli-zipped"
        )
        if os.path.exists(sokketter_cli_zip_folder):
            shutil.rmtree(sokketter_cli_zip_folder)

        os.makedirs(sokketter_cli_zip_folder)

        shutil.copy(self.__get_cli_executable_path(), sokketter_cli_zip_folder)

        zip_name = shutil.make_archive(
            base_name=f"sokketter-cli-{self.version}-{self.system.value}-{self.os_version}-{self.architecture.value}",
            format="zip",
            root_dir=sokketter_cli_zip_folder,
        )

        shutil.move(
            src=os.path.join(self.workspace, zip_name),
            dst=sokketter_cli_folder,
        )

        self.logger.info("CLI files packaged successfully.")

    def __get_cli_executable_path(self) -> str:
        """
        Get the built CLI executable path.
        """
        executable_name = (
            "sokketter-cli.exe"
            if self.system == System.WINDOWS
            else "sokketter-cli"
        )
        return os.path.join(self.temp_binary_output_dir, "bin", executable_name)

    def __compute_linux_deb_depends(self, binary_paths: list[str]) -> str:
        """
        Derive a versioned Depends field from the built binaries.

        dpkg-shlibdeps resolves minimum versions for linked libraries owned by installed
        distribution packages. Qt is supplied by an external package at install time,
        but the build may use a Qt SDK outside the package database, so Qt dependencies
        are declared explicitly by __get_linux_qt_deb_depends.
        """
        scratch_dir = os.path.join(
            self.temp_binary_output_dir, "sokketter-shlibdeps"
        )
        if os.path.exists(scratch_dir):
            shutil.rmtree(scratch_dir)

        debian_dir = os.path.join(scratch_dir, "debian")
        os.makedirs(debian_dir)

        with open(
            file=os.path.join(debian_dir, "control"), mode="w", encoding="utf-8"
        ) as file:
            file.write(
                "Source: sokketter\n"
                "Priority: optional\n"
                "Maintainer: Paul Ergard <64430090+morwy@users.noreply.github.com>\n"
                "\n"
                "Package: sokketter\n"
                "Architecture: any\n"
                "Depends: ${shlibs:Depends}\n"
                "Description: UI application for controlling connected power strips and sockets.\n"
            )

        command = ["dpkg-shlibdeps", "-O", "--ignore-missing-info"]
        for binary_path in binary_paths:
            command.extend(["-e", binary_path])

        try:
            result = subprocess.run(
                command,
                check=True,
                capture_output=True,
                text=True,
                cwd=scratch_dir,
            )
        finally:
            shutil.rmtree(scratch_dir)

        shlibs_depends = ""
        for line in result.stdout.splitlines():
            if line.startswith("shlibs:Depends="):
                shlibs_depends = line.split("=", maxsplit=1)[1].strip()
                break

        return shlibs_depends

    def __get_linux_qt_runtime_version(self) -> str:
        """
        Resolve the Qt runtime version shipped by the target Linux distro.

        Debian package metadata must be aligned to the distro runtime rather than the
        SDK used during the build. Using a newer SDK version here creates impossible
        dependency constraints when the workstation only has the distro's older Qt
        packages available.
        """
        distro_name = Environment.get_os_name()
        distro_version = Environment.get_os_version()

        if distro_name == "ubuntu":
            if distro_version.startswith("24.04"):
                return "6.4"
            if distro_version.startswith("22.04"):
                return "6.2"

        elif distro_name == "debian":
            if distro_version.startswith("12"):
                return "6.2"
            if distro_version.startswith("13"):
                return "6.4"

        return ".".join(self.qt_version.split(".")[:2])

    def __get_linux_qt_deb_depends(self) -> list[str]:
        """
        Return the external Qt runtime packages required by the UI application.

        Debian package dependencies are pinned to the runtime version provided by the
        target distro rather than the Qt SDK used to compile the binary.
        """
        qt_version = self.__get_linux_qt_runtime_version()
        qt_packages = [
            "libqt6core6",
            "libqt6concurrent6",
            "libqt6dbus6",
            "libqt6gui6",
            "libqt6network6",
            "libqt6widgets6",
            # Ships the SVG icon engine/imageformat plugins used by the checkbox and
            # radio button stylesheets; dpkg-shlibdeps cannot detect it since the
            # plugins are loaded dynamically rather than linked directly.
            "libqt6svg6",
        ]
        qt_depends = [
            f"{package} (>= {qt_version}) | {package}t64 (>= {qt_version})"
            for package in qt_packages
        ]
        qt_depends.append(f"qt6-qpa-plugins (>= {qt_version})")
        return qt_depends

    def __package_linux_ui_deb(self) -> None:
        """
        Package the Linux UI application as a Debian package.
        """
        self.logger.info("Starting the packaging of Linux UI Debian package.")

        package_name = "sokketter"
        package_version = self.version
        package_architecture = self.__get_debian_architecture()
        deb_root_folder = os.path.join(
            self.temp_binary_output_dir, f"{package_name}-deb-root"
        )

        if os.path.exists(deb_root_folder):
            shutil.rmtree(deb_root_folder)

        debian_folder = os.path.join(deb_root_folder, "DEBIAN")
        usr_bin_folder = os.path.join(deb_root_folder, "usr", "bin")
        applications_folder = os.path.join(
            deb_root_folder, "usr", "share", "applications"
        )
        icons_folder = os.path.join(
            deb_root_folder, "usr", "share", "icons", "hicolor", "256x256", "apps"
        )
        udev_rules_folder = os.path.join(deb_root_folder, "lib", "udev", "rules.d")

        for folder in [
            debian_folder,
            usr_bin_folder,
            applications_folder,
            icons_folder,
            udev_rules_folder,
        ]:
            os.makedirs(folder, exist_ok=True)
            os.chmod(folder, 0o755)

        shutil.copy(
            os.path.join(self.temp_binary_output_dir, "bin", "sokketter"),
            os.path.join(usr_bin_folder, "sokketter"),
        )
        os.chmod(os.path.join(usr_bin_folder, "sokketter"), 0o755)
        shutil.copy(
            self.__get_cli_executable_path(),
            os.path.join(usr_bin_folder, "sokketter-cli"),
        )
        os.chmod(os.path.join(usr_bin_folder, "sokketter-cli"), 0o755)

        desktop_file_path = os.path.join(applications_folder, "sokketter.desktop")
        shutil.copy(
            os.path.join(
                self.workspace, "sokketter-ui", "resources", "sokketter.desktop"
            ),
            desktop_file_path,
        )
        os.chmod(desktop_file_path, 0o644)
        with open(file=desktop_file_path, mode="r", encoding="utf-8") as file:
            desktop_file_lines = file.readlines()

        with open(file=desktop_file_path, mode="w", encoding="utf-8") as file:
            for line in desktop_file_lines:
                if line.startswith("Exec="):
                    file.write("Exec=/usr/bin/sokketter %u\n")
                elif line.startswith("X-AppImage-Version="):
                    file.write(f"X-AppImage-Version={self.version}\n")
                elif line.startswith("X-AppImage-Arch="):
                    file.write(f"X-AppImage-Arch={self.architecture.value}\n")
                else:
                    file.write(line)

        shutil.copy(
            os.path.join(
                self.workspace,
                "sokketter-ui",
                "resources",
                "icons",
                "socket-icon-256x256.png",
            ),
            os.path.join(icons_folder, "sokketter-icon.png"),
        )
        os.chmod(os.path.join(icons_folder, "sokketter-icon.png"), 0o644)

        shutil.copy(
            os.path.join(self.workspace, "udev-rules", "60-sokketter.rules"),
            os.path.join(udev_rules_folder, "60-sokketter.rules"),
        )
        os.chmod(os.path.join(udev_rules_folder, "60-sokketter.rules"), 0o644)

        package_depends = self.__compute_linux_deb_depends(
            [
                os.path.join(usr_bin_folder, "sokketter"),
                os.path.join(usr_bin_folder, "sokketter-cli"),
            ]
        )
        package_dependencies = self.__get_linux_qt_deb_depends()
        if package_depends:
            qt_dependency_prefixes = (
                "libqt6core6",
                "libqt6concurrent6",
                "libqt6dbus6",
                "libqt6gui6",
                "libqt6network6",
                "libqt6widgets6",
                "libqt6svg6",
            )
            package_dependencies.extend(
                dependency
                for dependency in package_depends.split(", ")
                if not dependency.startswith(qt_dependency_prefixes)
            )

        depends_line = f"Depends: {', '.join(package_dependencies)}\n"
        control_content = f"""Package: {package_name}
Version: {package_version}
Section: utils
Priority: optional
Architecture: {package_architecture}
Maintainer: Paul Ergard <64430090+morwy@users.noreply.github.com>
{depends_line}Description: Application for controlling connected power strips and sockets.
 sokketter provides a Qt-based desktop interface and command-line utility for supported devices.
"""
        with open(
            file=os.path.join(debian_folder, "control"), mode="w", encoding="utf-8"
        ) as file:
            file.write(control_content)

        postinst_content = """#!/bin/sh
set -e

if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules || true
    udevadm trigger || true
fi

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications || true
fi

if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q /usr/share/icons/hicolor || true
fi

exit 0
"""
        postrm_content = """#!/bin/sh
set -e

if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules || true
    udevadm trigger || true
fi

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications || true
fi

if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q /usr/share/icons/hicolor || true
fi

exit 0
"""

        for script_name, script_content in [
            ("postinst", postinst_content),
            ("postrm", postrm_content),
        ]:
            script_path = os.path.join(debian_folder, script_name)
            with open(file=script_path, mode="w", encoding="utf-8") as file:
                file.write(script_content)
            os.chmod(script_path, 0o755)

        deb_filename = (
            f"{package_name}-{package_version}-{self.system.value}-{self.os_version}-"
            f"{self.architecture.value}.deb"
        )
        deb_output_path = os.path.join(
            self.results_output_dir, "sokketter", deb_filename
        )
        packing_command = [
            "dpkg-deb",
            "--build",
            "--root-owner-group",
            deb_root_folder,
            deb_output_path,
        ]
        self.__execute_command(packing_command)

        self.__validate_deb_package(deb_output_path)

        self.logger.info("Linux UI Debian package packaged successfully.")

    def __validate_deb_package(self, deb_path: str) -> None:
        """
        Validate the Debian package archive and its contents.
        """
        if not os.path.isfile(deb_path):
            raise FileNotFoundError(f"Debian package was not created: {deb_path}")

        self.logger.info("Validating Linux UI Debian package: %s", deb_path)
        self.__execute_command(["dpkg-deb", "--info", deb_path])
        contents = subprocess.run(
            ["dpkg-deb", "--contents", deb_path],
            check=True,
            capture_output=True,
            text=True,
        )
        if not any(
            fields and fields[-1] == "./usr/bin/sokketter-cli"
            for fields in (line.split() for line in contents.stdout.splitlines())
        ):
            raise FileNotFoundError(
                "Debian package did not include /usr/bin/sokketter-cli."
            )
        self.logger.info("Linux UI Debian package validation completed successfully.")

    def __validate_macos_app_bundle(self, app_path: str) -> None:
        """
        Validate that macdeployqt deployed the Qt frameworks into the application bundle.

        macdeployqt exits successfully even when it cannot find the bundle binary, and then
        deploys only the plugins, leaving an application that cannot start without Qt.
        """
        app = pathlib.Path(app_path)
        self.logger.info("Validating macOS application bundle: %s", app)

        with open(app / "Contents" / "Info.plist", "rb") as info_file:
            executable_name = plistlib.load(info_file).get(
                "CFBundleExecutable", ""
            )
        executable = app / "Contents" / "MacOS" / executable_name
        if not executable_name or not executable.is_file():
            raise FileNotFoundError(
                f"CFBundleExecutable '{executable_name}' does not exist in "
                f"{executable.parent}."
            )

        frameworks = app / "Contents" / "Frameworks"
        missing = [
            framework
            for framework in ("QtCore", "QtGui", "QtWidgets")
            if not (frameworks / f"{framework}.framework").is_dir()
        ]
        if missing:
            raise FileNotFoundError(
                f"Qt frameworks were not deployed to {frameworks}: {', '.join(missing)}."
            )

        self.logger.info("macOS application bundle validation completed successfully.")

    def __package_linux_app_image(self, sokketter_ui_folder, sokketter_ui_zip_folder):
        sokketter_app_image_folder = os.path.join(
            self.temp_binary_output_dir, "sokketter.AppImage"
        )
        os.makedirs(sokketter_app_image_folder, exist_ok=True)

        usr_bin_folder = os.path.join(sokketter_app_image_folder, "usr", "bin")
        os.makedirs(usr_bin_folder, exist_ok=True)

        shutil.copy(
            os.path.join(self.temp_binary_output_dir, "bin", "sokketter"),
            usr_bin_folder,
        )
        cli_executable_path = os.path.join(usr_bin_folder, "sokketter-cli")
        shutil.copy(self.__get_cli_executable_path(), cli_executable_path)
        os.chmod(cli_executable_path, 0o755)

        shutil.copy(
            os.path.join(
                self.workspace, "sokketter-ui", "resources", "sokketter.desktop"
            ),
            sokketter_app_image_folder,
        )

        shutil.copy(
            os.path.join(
                self.workspace,
                "sokketter-ui",
                "resources",
                "icons",
                "socket-icon-256x256.png",
            ),
            os.path.join(sokketter_app_image_folder, "sokketter-icon.png"),
        )

        desktop_file_path = os.path.join(
            sokketter_app_image_folder, "sokketter.desktop"
        )
        with open(file=desktop_file_path, mode="r", encoding="utf-8") as file:
            desktop_file_lines = file.readlines()

        with open(file=desktop_file_path, mode="w", encoding="utf-8") as file:
            for line in desktop_file_lines:
                if line.startswith("X-AppImage-Version="):
                    file.write(f"X-AppImage-Version={self.version}\n")
                else:
                    file.write(line)

        linuxdeployqt_idiot_fix_folder_path = os.path.join(
            sokketter_app_image_folder, "usr", "share", "doc", "libc6"
        )
        os.makedirs(linuxdeployqt_idiot_fix_folder_path, exist_ok=True)
        linuxdeployqt_idiot_fix_path = os.path.join(
            linuxdeployqt_idiot_fix_folder_path, "copyright"
        )
        pathlib.Path(linuxdeployqt_idiot_fix_path).touch()

        linuxdeployqt_path = os.path.join(
            self.workspace,
            f"linuxdeployqt-continuous-{self.__get_linuxdeployqt_architecture()}.AppImage",
        )

        packing_command = [
            linuxdeployqt_path,
            os.path.join(usr_bin_folder, "sokketter"),
            "-appimage",
            f"-executable={os.path.join(usr_bin_folder, 'sokketter')}",
            f"-executable={cli_executable_path}",
            "-verbose=2",
            "-unsupported-allow-new-glibc",
            "-qmake=" + self.__resolve_qt_tool("qmake"),
        ]
        self.__execute_command(
            cmake_command=packing_command, cwd=sokketter_ui_zip_folder
        )

        appimage_pattern = os.path.join(
            sokketter_ui_zip_folder, "sokketter-*.AppImage"
        )
        appimage_files = glob.glob(appimage_pattern)

        for appimage_file in appimage_files:
            new_appimage_path = os.path.join(
                sokketter_ui_zip_folder, "sokketter.AppImage"
            )
            os.rename(appimage_file, new_appimage_path)
            self.logger.info("Renamed %s to %s", appimage_file, new_appimage_path)
            break

        zip_name = shutil.make_archive(
            base_name=f"sokketter-{self.version}-{self.system.value}-{self.os_version}-{self.architecture.value}",
            format="zip",
            root_dir=sokketter_ui_zip_folder,
        )

        shutil.move(
            src=os.path.join(self.workspace, zip_name),
            dst=sokketter_ui_folder,
        )

    def __resolve_inno_setup_compiler(self) -> str:
        """
        Resolve the Inno Setup command-line compiler (ISCC.exe) executable path.
        """
        compiler_path = shutil.which("ISCC")
        if compiler_path:
            return compiler_path

        program_files_variables = [
            "ProgramFiles(x86)",
            "ProgramFiles",
            "ProgramW6432",
        ]

        search_roots = [
            os.environ.get(variable) for variable in program_files_variables
        ]

        local_app_data = os.environ.get("LOCALAPPDATA")
        if local_app_data:
            search_roots.append(os.path.join(local_app_data, "Programs"))

        for search_root in search_roots:
            if not search_root:
                continue

            for version_folder in ("Inno Setup 7", "Inno Setup 6"):
                candidate = os.path.join(search_root, version_folder, "ISCC.exe")
                if os.path.isfile(candidate):
                    return candidate

        raise FileNotFoundError(
            "Could not find 'ISCC.exe'. Install Inno Setup "
            "(winget install --id JRSoftware.InnoSetup) or add it to PATH."
        )

    def __get_inno_setup_architecture_settings(self) -> tuple[str, str]:
        """
        Get the Inno Setup architecture directives for the current platform.
        """
        if self.architecture == Architecture.X86_64:
            return ("x64compatible", "x64compatible")

        if self.architecture == Architecture.ARM64:
            return ("arm64", "arm64")

        raise EnvironmentError(
            f"Unsupported Inno Setup architecture: {self.architecture.value}"
        )

    def __create_inno_setup_script(
        self, source_folder: str, output_folder: str, output_base_name: str
    ) -> str:
        """
        Generate the Inno Setup script describing the UI installation package.
        """
        icon_path = os.path.join(
            self.workspace, "sokketter-ui", "resources", "icons", "socket-icon.ico"
        )
        license_path = os.path.join(self.workspace, "LICENSE")

        (
            architectures_allowed,
            architectures_install_in_64_bit_mode,
        ) = self.__get_inno_setup_architecture_settings()

        script_contents = f"""; Generated by Build.py, do not edit manually.
[Setup]
AppId={{{{{INNO_SETUP_APP_ID}}}
AppName=sokketter
AppVersion={self.version}
AppPublisher=Paul Ergård
AppPublisherURL=https://github.com/morwy/sokketter
AppSupportURL=https://github.com/morwy/sokketter/issues
AppUpdatesURL=https://github.com/morwy/sokketter/releases
DefaultDirName={{autopf}}\\sokketter
DefaultGroupName=sokketter
DisableProgramGroupPage=yes
UninstallDisplayName={INNO_SETUP_DISPLAY_NAME}
UninstallDisplayIcon={{app}}\\sokketter.exe
LicenseFile={license_path}
SetupIconFile={icon_path}
OutputDir={output_folder}
OutputBaseFilename={output_base_name}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern dynamic windows11
ArchitecturesAllowed={architectures_allowed}
ArchitecturesInstallIn64BitMode={architectures_install_in_64_bit_mode}
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{{cm:CreateDesktopIcon}}"; GroupDescription: "{{cm:AdditionalIcons}}"; Flags: unchecked

[Files]
Source: "{source_folder}\\*"; DestDir: "{{app}}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{{autoprograms}}\\sokketter"; Filename: "{{app}}\\sokketter.exe"
Name: "{{autodesktop}}\\sokketter"; Filename: "{{app}}\\sokketter.exe"; Tasks: desktopicon

[Run]
Filename: "{{app}}\\sokketter.exe"; Description: "{{cm:LaunchProgram,sokketter}}"; Flags: nowait postinstall skipifsilent
"""

        script_path = os.path.join(self.temp_build_output_dir, "sokketter.iss")
        with open(file=script_path, mode="w", encoding="utf-8") as file:
            file.write(script_contents)

        return script_path

    @staticmethod
    def __read_inno_setup_display_name() -> str | None:
        """
        Read the display name of the installed Windows UI package from its uninstall registry
        entry, for a per-user installation first, then for an all-users one.
        """
        import winreg  # pylint: disable=import-outside-toplevel,import-error

        key_path = (
            "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
            f"{{{INNO_SETUP_APP_ID}}}_is1"
        )

        for root in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
            try:
                with winreg.OpenKey(
                    root, key_path, 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY
                ) as key:
                    value, _ = winreg.QueryValueEx(key, "DisplayName")
                    return str(value)
            except OSError:
                continue

        return None

    def __validate_inno_setup_package(self, installer_path: str) -> None:
        """
        Validate the Inno Setup package by performing a silent installation into a temporary folder.
        """
        if not os.path.isfile(installer_path):
            raise FileNotFoundError(
                f"Inno Setup package was not created: {installer_path}"
            )

        self.logger.info("Validating Windows UI installation package: %s", installer_path)

        validation_folder = os.path.join(
            self.temp_build_output_dir, "sokketter-installer-validation"
        )
        if os.path.exists(validation_folder):
            shutil.rmtree(validation_folder, ignore_errors=True)

        install_folder = os.path.join(validation_folder, "installed")
        os.makedirs(install_folder, exist_ok=True)

        log_path = os.path.join(validation_folder, "install.log")

        try:
            self.__execute_command(
                [
                    installer_path,
                    "/VERYSILENT",
                    "/SUPPRESSMSGBOXES",
                    "/NORESTART",
                    "/SP-",
                    f"/DIR={install_folder}",
                    f"/LOG={log_path}",
                ]
            )

            installed_executable = os.path.join(install_folder, "sokketter.exe")
            if not os.path.isfile(installed_executable):
                raise FileNotFoundError(
                    f"Installation package did not deploy the UI executable: {installed_executable}"
                )

            installed_cli_executable = os.path.join(
                install_folder, "sokketter-cli.exe"
            )
            if not os.path.isfile(installed_cli_executable):
                raise FileNotFoundError(
                    "Installation package did not deploy the CLI executable: "
                    f"{installed_cli_executable}"
                )

            if not os.path.isfile(os.path.join(install_folder, "Qt6Core.dll")):
                raise FileNotFoundError(
                    "Installation package did not deploy the Qt6 runtime libraries."
                )

            uninstallers = glob.glob(os.path.join(install_folder, "unins*.exe"))
            if not uninstallers:
                raise FileNotFoundError(
                    "Installation package did not deploy an uninstaller."
                )

            display_name = self.__read_inno_setup_display_name()
            if display_name != INNO_SETUP_DISPLAY_NAME:
                raise ValueError(
                    "Installation package registered an unexpected uninstall display name: "
                    f"'{display_name}' instead of '{INNO_SETUP_DISPLAY_NAME}'."
                )

            self.__execute_command(
                [
                    uninstallers[0],
                    "/VERYSILENT",
                    "/SUPPRESSMSGBOXES",
                    "/NORESTART",
                ]
            )

        finally:
            shutil.rmtree(validation_folder, ignore_errors=True)

        self.logger.info(
            "Windows UI installation package validation completed successfully."
        )

    def __package_windows_ui_installer(
        self, sokketter_ui_folder: str, sokketter_ui_zip_folder: str
    ) -> None:
        """
        Package the Windows UI files into an Inno Setup installation package.
        """
        self.logger.info("Starting the packaging of Windows UI installation package.")

        output_base_name = (
            f"sokketter-{self.version}-{self.system.value}-{self.os_version}-"
            f"{self.architecture.value}-setup"
        )

        script_path = self.__create_inno_setup_script(
            source_folder=sokketter_ui_zip_folder,
            output_folder=sokketter_ui_folder,
            output_base_name=output_base_name,
        )

        packing_command = [
            self.__resolve_inno_setup_compiler(),
            script_path,
        ]
        self.__execute_command(packing_command)

        self.__validate_inno_setup_package(
            os.path.join(sokketter_ui_folder, f"{output_base_name}.exe")
        )

        self.logger.info("Windows UI installation package packaged successfully.")

    def __package_ui(self) -> None:
        """
        Package the UI files.
        """
        self.logger.info("Starting the packaging of UI files.")

        sokketter_ui_folder = os.path.join(self.results_output_dir, "sokketter")
        if os.path.exists(sokketter_ui_folder):
            shutil.rmtree(sokketter_ui_folder)

        os.makedirs(sokketter_ui_folder)

        sokketter_ui_zip_folder = os.path.join(
            self.temp_binary_output_dir, "sokketter-zipped"
        )
        if os.path.exists(sokketter_ui_zip_folder):
            shutil.rmtree(sokketter_ui_zip_folder)

        os.makedirs(sokketter_ui_zip_folder)

        if self.system == System.WINDOWS:
            shutil.copy(
                os.path.join(self.temp_binary_output_dir, "bin", "sokketter.exe"),
                sokketter_ui_zip_folder,
            )
            shutil.copy(self.__get_cli_executable_path(), sokketter_ui_zip_folder)
            packing_command = [
                self.__resolve_qt_tool("windeployqt"),
                os.path.join(sokketter_ui_zip_folder, "sokketter.exe"),
                sokketter_ui_zip_folder,
            ]
            self.__execute_command(packing_command)

            zip_name = shutil.make_archive(
                base_name=f"sokketter-{self.version}-{self.system.value}-{self.os_version}-{self.architecture.value}",
                format="zip",
                root_dir=sokketter_ui_zip_folder,
            )

            shutil.move(
                src=os.path.join(self.workspace, zip_name),
                dst=sokketter_ui_folder,
            )

            self.__package_windows_ui_installer(
                sokketter_ui_folder, sokketter_ui_zip_folder
            )

        elif self.system == System.MACOS:
            filename = "sokketter.app"
            macos_package_folder = os.path.join(sokketter_ui_zip_folder, "sokketter")
            os.makedirs(macos_package_folder)
            app_filepath = os.path.join(macos_package_folder, filename)
            cli_filepath = os.path.join(
                macos_package_folder,
                pathlib.Path(self.__get_cli_executable_path()).name,
            )

            shutil.copytree(
                src=os.path.join(self.temp_binary_output_dir, "bin", filename),
                dst=app_filepath,
                symlinks=True,
            )
            shutil.copy(self.__get_cli_executable_path(), cli_filepath)

            packing_command = [
                self.__resolve_qt_tool("macdeployqt"),
                app_filepath,
                "-verbose=2",
            ]
            self.__execute_command(packing_command)
            self.__validate_macos_app_bundle(app_filepath)

            packing_command = [
                "codesign",
                "--force",
                "--deep",
                "--sign",
                "-",
                "--timestamp=none",
                app_filepath,
            ]
            self.__execute_command(packing_command)
            # Keep the CLI's reverse-DNS signing identifier (set at build time in
            # sokketter-cli/CMakeLists.txt): without it, macOS 27 hides the MAC
            # addresses the CLI needs to identify LAN power strips.
            self.__execute_command(
                [
                    "codesign",
                    "--force",
                    "--sign",
                    "-",
                    "--timestamp=none",
                    "--identifier",
                    "io.github.morwy.sokketter-cli",
                    cli_filepath,
                ]
            )

            zip_name = os.path.join(
                self.workspace,
                f"sokketter-{self.version}-{self.system.value}-{self.os_version}-{self.architecture.value}.zip",
            )

            packing_command = [
                "ditto",
                "-c",
                "-k",
                "--keepParent",
                "--sequesterRsrc",
                macos_package_folder,
                zip_name,
            ]
            self.__execute_command(packing_command)

            shutil.move(
                src=zip_name,
                dst=sokketter_ui_folder,
            )

            dmg_filename = os.path.join(
                sokketter_ui_folder,
                f"sokketter-{self.version}-{self.system.value}-{self.os_version}-{self.architecture.value}.dmg",
            )

            self.__create_dmg(
                app_path=app_filepath,
                cli_path=cli_filepath,
                output_path=dmg_filename,
            )

        elif self.system == System.LINUX:
            shutil.copy(self.__get_cli_executable_path(), sokketter_ui_zip_folder)
            self.__package_linux_app_image(sokketter_ui_folder, sokketter_ui_zip_folder)
            self.__package_linux_ui_deb()

        self.logger.info("UI files packaged successfully.")

    def __package(self) -> None:
        """
        Package the built binaries.
        """
        self.logger.info("Starting the packaging process.")

        self.__package_library()
        self.__package_cli()
        self.__package_ui()

        self.logger.info("Packaging completed successfully.")

    def run(self) -> None:
        """
        Run the build process.
        """
        self.logger.info("Starting the build process.")

        if BuildStage.CLEAN.value in self.stages or BuildStage.ALL.value in self.stages:
            self.__clean()

        if (
            BuildStage.CONFIGURE.value in self.stages
            or BuildStage.ALL.value in self.stages
        ):
            self.__configure()

        if BuildStage.BUILD.value in self.stages or BuildStage.ALL.value in self.stages:
            self.__build()

        if (
            BuildStage.VERIFY.value in self.stages
            or BuildStage.ALL.value in self.stages
        ):
            self.__verify_build()

        if (
            BuildStage.TEST.value in self.stages
            or BuildStage.ALL.value in self.stages
        ):
            self.__test()

        if (
            BuildStage.PACKAGE.value in self.stages
            or BuildStage.ALL.value in self.stages
        ):
            self.__package()

        self.logger.info("Build process completed successfully.")


# --------------------------------------------------------------------------------------------------
#
# Entry point.
#
# --------------------------------------------------------------------------------------------------
if __name__ == "__main__":
    logging.basicConfig(
        level=logging.DEBUG,
        format="%(asctime)s [%(levelname)s] %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
        handlers=[
            logging.StreamHandler(sys.stdout),
            logging.FileHandler("build.log", mode="w"),
        ],
    )

    parser = argparse.ArgumentParser(
        description="Build script for the sokketter project."
    )

    parser.add_argument(
        "--stages",
        type=str,
        nargs="*",
        metavar="STAGES",
        default=[BuildStage.ALL],
        choices=[stage.value for stage in BuildStage],
        help=f"Stages to run (default: {BuildStage.ALL.name}). Available stages: {', '.join(stage.value for stage in BuildStage)}.",
    )

    parser.add_argument(
        "--qt-version",
        type=lambda value: (
            value
            if value == "latest" or re.fullmatch(r"\d+\.\d+(?:\.\d+)?", value)
            else parser.error(
                "argument --qt-version: must be 'latest' or a two-/three-component version"
            )
        ),
        default="latest",
        metavar="QT_VERSION",
        help="Qt version to use (default: latest; format: major.minor[.patch]).",
    )

    host_architecture = Environment.get_architecture()

    parser.add_argument(
        "--architecture",
        type=Architecture,
        choices=list(Architecture),
        default=host_architecture,
        metavar="ARCHITECTURE",
        help=(
            "Target architecture for the build "
            f"(default: current host architecture, which is currently {host_architecture.value})."
        ),
    )

    args = parser.parse_args()

    if not args.stages:
        print("No stages specified. Use --help to see available stages.")
        sys.exit(1)

    if args.architecture != host_architecture:
        parser.error(
            "Cross-compilation is not supported yet. "
            f"Requested --architecture={args.architecture.value}, "
            f"but host architecture is {host_architecture.value}."
        )

    Build(args.stages, args.qt_version, args.architecture).run()
