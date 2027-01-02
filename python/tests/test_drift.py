"""Keeps the bindings in step with libsokketter.h: a new enum value, function, member or struct
field in the public header fails here until the package covers it or lists it as left out."""

import re
from typing import Dict, List, Tuple

import pytest

import sokketter
from sokketter import _sokketter
from conftest import repository_root

HEADER = repository_root() / "libsokketter" / "include" / "libsokketter.h"

#
# C++ names that are not one to one in Python, with their Python names.
#
ENUM_NAMES = {
    "logging_level": "LoggingLevel",
    "operation_result": "OperationResult",
    "device_bus": "DeviceBus",
    "power_strip_authentication_type": "AuthenticationType",
    "enumeration_status": "EnumerationStatus",
}

STRUCT_NAMES = {
    "callback_response_structure": "LogMessage",
    "settings_structure": "Settings",
    "update_check_status": "UpdateCheckStatus",
    "socket_configuration": "SocketConfiguration",
    "power_strip_settings": "PowerStripSettings",
    "power_strip_info": "PowerStripInfo",
    "device_filter": "DeviceFilter",
}

#
# Functions and members with no Python function of the same name, and why.
#
LEFT_OUT_FUNCTIONS = {
    "enumeration_status_to_string": "str(EnumerationStatus.x)",
    "power_strip_authentication_type_to_string": "str(AuthenticationType.x)",
}

#
# Native functions under another name than the library's.
#
NATIVE_NAMES = {
    "start_device_search": "start_device_search_with_token",
    "set_settings": "set_logging",
}

LEFT_OUT_MEMBERS = {
    "to_string": "str(strip)",
}



def _header() -> str:
    text = HEADER.read_text(encoding="utf-8")
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def _enums() -> Dict[str, List[Tuple[str, int]]]:
    enums = {}
    pattern = r"enum\s+class\s+(?:\[\[nodiscard\]\]\s+)?(\w+)\s*(?::\s*\w+)?\s*\{([^}]*)\}"
    for name, body in re.findall(pattern, _header()):
        values = []
        for entry in body.split(","):
            match = re.match(r"\s*(\w+)\s*=\s*(\d+)\s*$", entry)
            if match:
                values.append((match.group(1), int(match.group(2))))
        enums[name] = values
    return enums


def _exported_functions() -> List[str]:
    return re.findall(r"auto\s+EXPORTED\s+(\w+)\s*\(", _header())


def _power_strip_members() -> List[str]:
    body = re.search(r"class\s+EXPORTED\s+power_strip\s*\{(.*?)\n\s*protected:", _header(), re.DOTALL)
    assert body, "power_strip class not found in the header"
    return sorted(set(re.findall(r"auto\s+(\w+)\s*\(", body.group(1))))


def _struct_fields() -> Dict[str, List[str]]:
    structs = {}
    for name, body in re.findall(
        r"struct\s+(?:\[\[nodiscard\]\]\s+)?(?:EXPORTED\s+)?(\w+)\s*\{(.*?)\n\s*\};", _header(), re.DOTALL
    ):
        if "(" in body and name not in STRUCT_NAMES:
            continue
        fields = re.findall(r"^\s*[\w:<>,\s\*]+?[\s\*]+(\w+)\s*(?:=[^;]*)?;\s*$", body, re.MULTILINE)
        structs[name] = fields
    return structs


def test_header_is_parsed() -> None:
    assert len(_enums()) == len(ENUM_NAMES)
    assert "devices" in _exported_functions()
    assert "power" in _power_strip_members()
    assert "sockets" in _struct_fields()["power_strip_settings"]


@pytest.mark.parametrize("cpp_name", sorted(ENUM_NAMES))
def test_enum_matches_the_header(cpp_name: str) -> None:
    python_enum = getattr(sokketter, ENUM_NAMES[cpp_name])

    assert [(member.name, member.value) for member in python_enum] == _enums()[cpp_name]


def test_every_function_has_a_counterpart() -> None:
    missing = [
        name
        for name in _exported_functions()
        if name not in LEFT_OUT_FUNCTIONS and not callable(getattr(sokketter, name, None))
    ]

    assert missing == []


def test_every_power_strip_member_has_a_counterpart() -> None:
    missing = [
        name
        for name in _power_strip_members()
        if name not in LEFT_OUT_MEMBERS and not hasattr(sokketter.PowerStrip, name)
    ]

    assert missing == []


@pytest.mark.parametrize("cpp_name", sorted(STRUCT_NAMES))
def test_struct_fields_are_attributes(cpp_name: str) -> None:
    python_class = getattr(sokketter, STRUCT_NAMES[cpp_name])
    fields = _struct_fields()[cpp_name]

    assert fields
    assert [field for field in fields if not hasattr(python_class, field)] == []


def test_left_out_names_still_exist() -> None:
    assert set(LEFT_OUT_FUNCTIONS) <= set(_exported_functions())
    assert set(LEFT_OUT_MEMBERS) <= set(_power_strip_members())


def test_native_module_has_every_function() -> None:
    for name in _exported_functions():
        assert hasattr(_sokketter, NATIVE_NAMES.get(name, name)), name
