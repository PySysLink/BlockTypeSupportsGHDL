import hashlib
import html
import re
import shutil
import subprocess
from dataclasses import dataclass
from pathlib import Path

import pysyslink_toolkit
from pysyslink_toolkit.BlockRenderInformation import BlockRenderInformation
from pysyslink_toolkit.HighLevelBlock import HighLevelBlock
from pysyslink_toolkit.LowLevelBlockStructure import LowLevelBlock, LowLevelBlockStructure
from pysyslink_toolkit.PortType import FullySupportedSignalValueType, PortType
from pysyslink_toolkit.logs import get_logger

log = get_logger("render")


@dataclass
class VhdlPort:
    name: str
    is_input: bool
    vhdl_type: str
    kind: str  # Prefix of the properties of the low level block


class GhdlPlugin(pysyslink_toolkit.BlockLibraryPlugin):
    # The low level block has its ports in this order
    _SIGNAL_TYPES = {
        "Boolean": FullySupportedSignalValueType.Bool,
        "BooleanVector": FullySupportedSignalValueType.BoolMatrix,
        "Unsigned": FullySupportedSignalValueType.Double,
        "Signed": FullySupportedSignalValueType.Double,
    }
    _PORT_KINDS = {
        **dict.fromkeys(("boolean", "bit", "std_logic", "std_ulogic"), "Boolean"),
        **dict.fromkeys(("bit_vector", "std_logic_vector", "std_ulogic_vector"), "BooleanVector"),
        **dict.fromkeys(("unsigned", "u_unsigned", "unresolved_unsigned"), "Unsigned"),
        # For GHDL, all the integers are signed and have 32 bits
        **dict.fromkeys(("signed", "u_signed", "unresolved_signed", "integer", "natural", "positive"), "Signed"),
    }

    def _compile_block(self, high_level_block: HighLevelBlock, pslk_path: str) -> LowLevelBlockStructure:
        files = self._get_vhdl_files(high_level_block, pslk_path)
        entity, inputs, outputs = self._inspect_design(high_level_block, files)
        if (len(inputs), len(outputs)) != (high_level_block.input_ports, high_level_block.output_ports):
            raise ValueError(
                f"The ports of the VHDL entity {entity} changed, reload the system to update the block "
                f"{high_level_block.label}"
            )
        executable, arguments = self._build_design(high_level_block, files, entity, pslk_path)

        # The order in the entity can be different from the one of the low level block
        ordered_inputs, ordered_outputs = self._sort_by_kind(inputs), self._sort_by_kind(outputs)

        def get_names(ports, kind):
            return [port.name for port in ports if port.kind == kind]

        block = LowLevelBlock(
            id=high_level_block.id,
            name=f"GHDL {high_level_block.label} Low Level",
            block_type="GHDL",
            block_class="GHDLBlocks/GHDL",
            input_port_number=len(inputs),
            input_port_types=[self._get_port_type(port).to_string() for port in ordered_inputs],
            output_port_number=len(outputs),
            output_port_types=[self._get_port_type(port).to_string() for port in ordered_outputs],
            **{
                "SimulationExecutable[string]": executable,
                "SimulationArguments[vector<string>]": arguments,
                "VpiLibraryPath[string]": "",
                "TopEntity[string]": entity,
                "ClockPort[string]": self._get_property_value(high_level_block, "ClockPort"),
                "ResetPort[string]": self._get_property_value(high_level_block, "ResetPort"),
                "ResetActiveLevel[bool]": self._get_property_value(high_level_block, "ResetActiveLevel"),
                "ResetCycles[int]": int(self._get_property_value(high_level_block, "ResetCycles")),
                **{f"{kind}Inputs[vector<string>]": get_names(inputs, kind) for kind in self._SIGNAL_TYPES},
                **{f"{kind}Outputs[vector<string>]": get_names(outputs, kind) for kind in self._SIGNAL_TYPES},
                "SampleTime[double]": float(self._get_property_value(high_level_block, "SampleTime")),
            },
        )
        port_map = {
            (direction, index): (block.id, ordered_ports.index(port))
            for direction, ports, ordered_ports in (
                ("input", inputs, ordered_inputs), ("output", outputs, ordered_outputs)
            )
            for index, port in enumerate(ports)
        }
        return LowLevelBlockStructure([block], [], port_map)

    def _get_block_render_information(self, high_level_block: HighLevelBlock, pslk_path: str) -> BlockRenderInformation:
        render_information = super()._get_block_render_information(high_level_block, pslk_path)
        try:
            files = self._get_vhdl_files(high_level_block, pslk_path)
            entity, inputs, outputs = self._inspect_design(high_level_block, files)
        except (OSError, ValueError) as error:
            # The block keeps its ports, so that an error while the code is edited does not remove its links. The HTML
            # of the block shows the error.
            log.warning("Unable to inspect the VHDL design of %s: %s", high_level_block.label, error)
            render_information.input_ports = high_level_block.input_ports
            render_information.output_ports = high_level_block.output_ports
            render_information.input_port_types = high_level_block.input_port_types
            render_information.output_port_types = high_level_block.output_port_types
            return render_information

        render_information.text = entity
        render_information.input_ports = len(inputs)
        render_information.output_ports = len(outputs)
        # The ports of an inheritance group have the same type, so each port is in its own group
        render_information.input_port_types = [self._get_port_type(port, group) for group, port in enumerate(inputs)]
        render_information.output_port_types = [self._get_port_type(port, group) for group, port in enumerate(outputs, len(inputs))]
        render_information.input_port_labels = [port.name for port in inputs]
        render_information.output_port_labels = [port.name for port in outputs]
        return render_information

    def _get_block_html(self, high_level_block: HighLevelBlock, pslk_path: str) -> str:
        try:
            files = self._get_vhdl_files(high_level_block, pslk_path)
            entity, inputs, outputs = self._inspect_design(high_level_block, files)
        except (OSError, ValueError) as error:
            return f"<div class='ghdl-error'>{html.escape(str(error))}</div>"

        def table(title, ports):
            rows = "".join(
                f"<tr><td>{html.escape(port.name)}</td><td>{html.escape(port.vhdl_type)}</td>"
                f"<td>{self._SIGNAL_TYPES[port.kind].value}</td></tr>".replace("matrix<bool>", "matrix&lt;bool&gt;")
                for port in ports
            )
            return (
                f"<h3>{title} ({len(ports)})</h3>"
                f"<table><tr><th>Port</th><th>VHDL type</th><th>Signal type</th></tr>{rows}</table>"
            )

        return (
            "<style>.ghdl-info{font-family:sans-serif;font-size:13px}"
            ".ghdl-info table{border-collapse:collapse;width:100%;margin:6px 0}"
            ".ghdl-info th,.ghdl-info td{border:1px solid #ccc;padding:4px 6px;text-align:left}</style>"
            f"<div class='ghdl-info'><h2>{html.escape(entity)}</h2>"
            + table("Inputs", inputs)
            + table("Outputs", outputs)
            + "<h3>Files</h3><ul>"
            + "".join(f"<li>{html.escape(str(path))}</li>" for path in files)
            + "</ul></div>"
        )

    def _get_vhdl_files(self, block, pslk_path):
        files = [
            (Path(pslk_path).resolve().parent / path).resolve()
            for path in self._get_property_value(block, "VhdlFiles") if path
        ]
        if not files:
            raise ValueError(f"The block {block.label} has no VhdlFiles")
        for path in files:
            if not path.is_file():
                raise FileNotFoundError(f"VHDL file not found: {path}")
        return files

    def _inspect_design(self, block, files):
        """Name of the top entity, and its inputs and outputs without the clock and the reset"""
        entity = self._get_property_value(block, "TopEntity").strip()
        text, declaration = self._find_entity(files, entity)
        entity = declaration["name"]

        ports = self._parse_ports(text[declaration.end():], entity)
        special_ports = [
            name.strip() for name in (
                self._get_property_value(block, "ClockPort"), self._get_property_value(block, "ResetPort")
            )
        ]
        if not special_ports[0]:
            raise ValueError(f"The block {block.label} has no ClockPort")
        input_names = {port.name.lower() for port in ports if port.is_input}
        for name in filter(None, special_ports):
            if name.lower() not in input_names:
                raise ValueError(f"The VHDL entity {entity} has no input {name}")

        ports = [port for port in ports if port.name.lower() not in [name.lower() for name in special_ports]]
        for port in ports:
            if port.kind is None:
                raise ValueError(
                    f"The port {port.name} of the VHDL entity {entity} has a type that is not supported: {port.vhdl_type}"
                )
        return entity, [port for port in ports if port.is_input], [port for port in ports if not port.is_input]

    @staticmethod
    def _find_entity(files, name):
        for path in reversed(files):
            text = path.read_text(encoding="utf-8", errors="replace")
            # Without comments and strings, that can contain anything
            text = re.sub(
                r'"[^"\n]*"|--[^\n]*|/\*.*?\*/', lambda match: '""' if match[0][0] == '"' else " ", text, flags=re.DOTALL
            )
            declarations = list(re.finditer(r"\bentity\s+(?P<name>\w+)\s+is\b", text, re.IGNORECASE))
            for declaration in reversed(declarations):
                if not name or declaration["name"].lower() == name.lower():
                    return text, declaration
        raise ValueError(f"The VHDL files have no entity {name}")

    @classmethod
    def _parse_ports(cls, text, entity):
        """The ports of an entity from the text after its 'is'"""
        # The port clause can only be before these words
        text = re.split(r"\b(?:end|begin)\b", text, maxsplit=1, flags=re.IGNORECASE)[0]
        clause = re.search(r"\bport\s*\(", text, re.IGNORECASE)
        if clause is None:
            raise ValueError(f"The VHDL entity {entity} has no ports")
        declarations = [""]
        depth = 1
        for character in text[clause.end():]:
            depth += {"(": 1, ")": -1}.get(character, 0)
            if depth == 0:
                break
            if character == ";" and depth == 1:
                declarations.append("")
            else:
                declarations[-1] += character
        if depth != 0:
            raise ValueError(f"The port clause of the VHDL entity {entity} is not closed")

        ports = []
        for declaration in filter(None, map(str.strip, declarations)):
            match = re.fullmatch(
                r"(?:signal\s+)?(?P<names>\w+(?:\s*,\s*\w+)*)\s*:\s*(?:(?P<mode>in|out|inout|buffer|linkage)\s+)?"
                r"(?P<type>.+?)(?:\s*:=.*)?",
                declaration, re.IGNORECASE | re.DOTALL,
            )
            if match is None:
                raise ValueError(f"Unable to understand a port of the VHDL entity {entity}: {declaration}")
            mode = (match["mode"] or "in").lower()
            vhdl_type = " ".join(match["type"].split())
            type_name = re.match(r"[\w.]*", vhdl_type)[0].split(".")[-1].lower()
            for name in re.split(r"\s*,\s*", match["names"]):
                if mode not in ("in", "out", "buffer"):
                    raise ValueError(f"The port {name} of the VHDL entity {entity} has a mode that is not supported: {mode}")
                ports.append(VhdlPort(name, mode == "in", vhdl_type, cls._PORT_KINDS.get(type_name)))
        return ports

    def _build_design(self, block, files, entity, pslk_path):
        """The executable of the elaborated design and its arguments"""
        ghdl_path = shutil.which("ghdl")
        if ghdl_path is None:
            raise RuntimeError("GHDL is required to simulate VHDL designs, and the ghdl command was not found")
        generics = self._get_property_value(block, "Generics")
        for generic in generics:
            if re.fullmatch(r"\w+=.*", generic) is None:
                raise ValueError(f"Wrong value in the Generics of the block {block.label}, it must be like NAME=VALUE: {generic}")

        build_directory = self._get_build_directory(block, pslk_path)
        shutil.rmtree(build_directory, ignore_errors=True)
        build_directory.mkdir(parents=True)

        options = [f"--std={self._get_property_value(block, 'VhdlStandard')}", f"--workdir={build_directory}"]
        # The assertions of the ieee libraries warn about unknown values before the reset
        run_arguments = [*(f"-g{generic}" for generic in generics), "--ieee-asserts=disable-at-0"]
        self._run_ghdl([ghdl_path, "-a", *options, *map(str, files)], build_directory, "analyze")

        version = self._run_ghdl([ghdl_path, "--version"], build_directory, "get the version of")
        if re.search(r"mcode|jit", version, re.IGNORECASE):
            # This backend does not create executables
            self._run_ghdl([ghdl_path, "-e", *options, entity], build_directory, "elaborate")
            return ghdl_path, ["-r", *options, entity, *run_arguments]
        executable = build_directory / entity.lower()
        self._run_ghdl([ghdl_path, "-e", *options, "-o", str(executable), entity], build_directory, "elaborate")
        return str(executable), run_arguments

    @staticmethod
    def _run_ghdl(command, directory, description):
        result = subprocess.run(command, cwd=directory, capture_output=True, text=True)
        output = result.stdout + result.stderr
        if result.returncode != 0:
            raise RuntimeError(f"Failed to {description} the VHDL design:\n{output}")
        return output

    @staticmethod
    def _get_build_directory(block, pslk_path):
        system_path = Path(pslk_path).resolve()
        system_hash = hashlib.sha256(str(system_path).encode("utf-8")).hexdigest()[:12]
        block_hash = hashlib.sha256(block.id.encode("utf-8")).hexdigest()[:12]
        return system_path.parent / "build" / "ghdl" / f"{system_path.stem}-{system_hash}" / block_hash

    def _sort_by_kind(self, ports):
        return sorted(ports, key=lambda port: list(self._SIGNAL_TYPES).index(port.kind))

    def _get_port_type(self, port, inheritance_group=0):
        return PortType(signal_value_type=self._SIGNAL_TYPES[port.kind], inheritance_group=inheritance_group)

    @staticmethod
    def _get_property_value(block, property_name):
        property_value = block.properties[property_name]
        return property_value["value"] if isinstance(property_value, dict) else property_value
