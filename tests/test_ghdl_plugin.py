"""Tests of the toolkit plugin. The ones that build a design are skipped without the ghdl command."""

import shutil
from pathlib import Path

import pytest

from pysyslink_toolkit.HighLevelBlock import HighLevelBlock
from pysyslink_toolkit.block_libraries.ParseBlockLibraries import (
    load_block_library_plugins_from_paths,
)

PLUGIN_DIRECTORY = Path(__file__).resolve().parents[1] / "toolkit_ghdl_plugin"
DESIGNS_DIRECTORY = Path(__file__).resolve().parent / "designs"

ENTITIES = """
entity helper is port (a : in bit); end entity;
/* entity commented is port (a : in bit); end entity; */
ENTITY Mixed IS
    -- port (wrong : in bit);
    generic (text : string := "-- ; port ("; N : natural := 3);
    PORT (
        count  : out ieee.numeric_std.unsigned(N * (2 + 1) - 1 downto 0); -- first; output
        Clk    : in  std_logic := '0';
        a, b   : in  std_ulogic;
        level  : integer range 0 to 15 := 2;
        signal data : in std_logic_vector (7
            downto 0) := (others => '0');
        flag   : buffer boolean
    );
END Mixed;
"""

needs_ghdl = pytest.mark.skipif(shutil.which("ghdl") is None, reason="GHDL is not installed")


@pytest.fixture(scope="module")
def plugin():
    return next(
        plugin
        for plugin in load_block_library_plugins_from_paths([str(PLUGIN_DIRECTORY)])
        if Path(plugin.block_library_plugin_config.yaml_filename).parent == PLUGIN_DIRECTORY
    )


@pytest.fixture
def pslk_path(tmp_path):
    directory = tmp_path / "my system"
    directory.mkdir()
    (directory / "mixed.vhd").write_text(ENTITIES)
    for path in DESIGNS_DIRECTORY.glob("*.vhd"):
        shutil.copy(path, directory)
    path = directory / "system.pslk"
    path.write_text("{}")
    return path


def create_block(plugin, pslk_path, **values):
    block = HighLevelBlock.from_dict(
        {
            "id": "block-id", "label": "my block", "inputPorts": 0, "inputPortTypes": [], "outputPorts": 0,
            "outputPortTypes": [], "blockLibrary": "ghdl_library", "blockType": "GHDL",
            "properties": {
                name: {"type": plugin.get_block_type_config("ghdl_library", "GHDL").configurationValues[name].type, "value": value}
                for name, value in values.items()
            },
        },
        {},
    )
    render = plugin.get_block_render_information(block, str(pslk_path))
    block.input_ports, block.output_ports = render.input_ports, render.output_ports
    block.input_port_types, block.output_port_types = render.input_port_types, render.output_port_types
    return block, render


def test_ports_of_the_entity(plugin, pslk_path):
    _, render = create_block(plugin, pslk_path, VhdlFiles=["mixed.vhd"])
    assert render.text == "Mixed"
    assert render.input_port_labels == ["a", "b", "level", "data"]
    assert render.output_port_labels == ["count", "flag"]
    assert [port_type.signal_value_type.value for port_type in render.input_port_types] == [
        "bool", "bool", "double", "matrix<bool>"
    ]
    assert [port_type.signal_value_type.value for port_type in render.output_port_types] == ["double", "bool"]
    # The toolkit makes the ports of each group have the same type
    groups = [port_type.inheritance_group for port_type in render.input_port_types + render.output_port_types]
    assert len(set(groups)) == len(groups)
    render.to_json()


def test_reset_is_not_a_port(plugin, pslk_path):
    _, render = create_block(plugin, pslk_path, VhdlFiles=["accumulator.vhd"], ResetPort="RST_N")
    assert render.input_port_labels == ["increment", "gain", "offset"]


def test_top_entity(plugin, pslk_path):
    _, render = create_block(plugin, pslk_path, VhdlFiles=["mixed.vhd"], TopEntity="HELPER", ClockPort="a")
    assert (render.text, render.input_ports, render.output_ports) == ("helper", 0, 0)
    _, render = create_block(plugin, pslk_path, VhdlFiles=["pipeline.vhd", "mixed.vhd"], TopEntity="pipeline")
    assert render.input_port_labels == ["d"]


def test_ports_are_kept_when_the_design_is_wrong(plugin, pslk_path):
    block, _ = create_block(plugin, pslk_path, VhdlFiles=["mixed.vhd"])
    (pslk_path.parent / "mixed.vhd").write_text("entity mixed is port (a")
    render = plugin.get_block_render_information(block, str(pslk_path))
    assert (render.input_ports, render.output_ports) == (4, 2)
    assert len(render.input_port_types) == 4
    assert "is not closed" in plugin.get_block_html(block, str(pslk_path))


@pytest.mark.parametrize("values, message", [
    ({}, "has no VhdlFiles"),
    ({"VhdlFiles": ["missing.vhd"]}, "VHDL file not found"),
    ({"VhdlFiles": ["mixed.vhd"], "TopEntity": "commented"}, "no entity commented"),
    ({"VhdlFiles": ["mixed.vhd"], "ClockPort": "flag"}, "has no input flag"),
    ({"VhdlFiles": ["mixed.vhd"], "ClockPort": ""}, "has no ClockPort"),
    ({"VhdlFiles": ["mixed.vhd"], "ResetPort": "rst"}, "has no input rst"),
    ({"VhdlFiles": ["messages.vhd"]}, "type that is not supported: real"),
    ({"VhdlFiles": ["pipeline.vhd"], "Generics": ["STAGES"]}, "must be like NAME=VALUE"),
])
def test_wrong_configuration(plugin, pslk_path, values, message):
    if "Generics" in values and shutil.which("ghdl") is None:
        pytest.skip("GHDL is not installed")
    block, _ = create_block(plugin, pslk_path, **values)
    with pytest.raises((ValueError, OSError), match=message):
        plugin.compile_block(block, str(pslk_path))


def test_changed_entity(plugin, pslk_path):
    block, _ = create_block(plugin, pslk_path, VhdlFiles=["mixed.vhd"])
    block.input_ports = 1
    with pytest.raises(ValueError, match="changed, reload the system"):
        plugin.compile_block(block, str(pslk_path))


def test_html(plugin, pslk_path):
    html = plugin.get_block_html(create_block(plugin, pslk_path, VhdlFiles=["mixed.vhd"])[0], str(pslk_path))
    for text in ("<h2>Mixed</h2>", "Inputs (4)", "<td>data</td><td>std_logic_vector (7 downto 0)</td><td>matrix&lt;bool&gt;</td>"):
        assert text in html


@needs_ghdl
def test_compiled_block(plugin, pslk_path):
    block, _ = create_block(
        plugin, pslk_path, VhdlFiles=["accumulator.vhd"], ResetPort="rst_n", ResetActiveLevel=False,
        Generics=["WIDTH=12"], SampleTime="1 / 1000",
    )
    structure = plugin.compile_block(block, str(pslk_path))
    # In the entity they are increment, gain and offset, and total, count and shifted
    assert structure.port_map == {
        ("input", 0): ("block-id", 1), ("input", 1): ("block-id", 0), ("input", 2): ("block-id", 2),
        ("output", 0): ("block-id", 1), ("output", 1): ("block-id", 0), ("output", 2): ("block-id", 2),
    }
    low_level_block = structure.blocks[0].to_dict()
    executable = Path(low_level_block.pop("SimulationExecutable[string]"))
    arguments = low_level_block.pop("SimulationArguments[vector<string>]")
    assert executable.is_file()
    assert "-gWIDTH=12" in arguments
    assert low_level_block == {
        "Id[string]": "block-id",
        "Name[string]": "GHDL my block Low Level",
        "BlockType[string]": "GHDL",
        "BlockClass[string]": "GHDLBlocks/GHDL",
        "InputPortNumber[int]": 3,
        "InputPortTypes[vector<string>]": ["FullySupportedSignalValue.double"] * 3,
        "OutputPortNumber[int]": 3,
        "OutputPortTypes[vector<string>]": ["FullySupportedSignalValue.double"] * 3,
        "VpiLibraryPath[string]": "",
        "TopEntity[string]": "accumulator",
        "ClockPort[string]": "clk",
        "ResetPort[string]": "rst_n",
        "ResetActiveLevel[bool]": False,
        "ResetCycles[int]": 1,
        "BooleanInputs[vector<string>]": [],
        "BooleanVectorInputs[vector<string>]": [],
        "UnsignedInputs[vector<string>]": ["gain"],
        "SignedInputs[vector<string>]": ["increment", "offset"],
        "BooleanOutputs[vector<string>]": [],
        "BooleanVectorOutputs[vector<string>]": [],
        "UnsignedOutputs[vector<string>]": ["count"],
        "SignedOutputs[vector<string>]": ["total", "shifted"],
        "SampleTime[double]": 0.001,
    }


@needs_ghdl
def test_errors_of_ghdl(plugin, pslk_path):
    path = pslk_path.parent / "pipeline.vhd"
    path.write_text(path.read_text().replace("q <= registers", "q <= missing"))
    block, _ = create_block(plugin, pslk_path, VhdlFiles=["pipeline.vhd"])
    with pytest.raises(RuntimeError, match=r"Failed to analyze the VHDL design:\n(.*\n)*.*missing"):
        plugin.compile_block(block, str(pslk_path))
