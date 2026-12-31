# BlockTypeSupportsGHDL

Plugin of the engine of PySysLink that simulates VHDL designs with GHDL. The design runs in its own GHDL process, that is connected with the block through a VPI module and a socket.

It is part of [PySysLink](https://github.com/PySysLink), an open source framework for the simulation of dynamic systems, and it is installed with [PySysLinkBaseBundle](https://github.com/PySysLink/PySysLinkBaseBundle). To use it, see the [installation](https://pysyslink.readthedocs.io/en/latest/installation.html) and the page of the [GHDL block](https://pysyslink.readthedocs.io/en/latest/blocks/ghdl_library/GHDL.html).

This page is for the developers of this repository.

## Low level block

The high level block, in `toolkit_ghdl_plugin`, analyzes and elaborates the VHDL files. The low level one uses a design that is already elaborated:

```sh
ghdl -a --std=08 --workdir=/path/to/work design.vhd
ghdl -e --std=08 --workdir=/path/to/work -o /path/to/work/top_entity top_entity
```

| Name | Type | Meaning |
| --- | --- | --- |
| `SimulationExecutable` | string | The elaborated design, or the `ghdl` command for the backends that do not create executables, like mcode. |
| `SimulationArguments` | string[] | GHDL run options, like `-gWIDTH=8` or `--wave=waves.ghw`. With the `ghdl` command, they start with `-r`, the options used to analyze the design, and the top entity. |
| `TopEntity` | string | Top-level VHDL entity. |
| `ClockPort`, `ResetPort`, `ResetActiveLevel`, `ResetCycles`, `SampleTime` | | Like in the high-level block. |
| `BooleanInputs`, `BooleanVectorInputs`, `UnsignedInputs`, `SignedInputs` | string[] | VHDL ports for the inputs, which are in this order. |
| `BooleanOutputs`, `BooleanVectorOutputs`, `UnsignedOutputs`, `SignedOutputs` | string[] | VHDL ports for the outputs, which are in this order. |
| `VpiLibraryPath` | string | The VPI module. If it is empty, the one installed with the plugin. |

The lists of ports that are not used can be omitted. Integers are signed ports.

## Building and testing

The simplest way is to build all the components together, with [PySysLinkBaseBundle](https://github.com/PySysLink/PySysLinkBaseBundle#building-from-the-sources). To build only this one, PySysLinkBase has to be installed:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
sudo cmake --install build
```

It also needs GHDL with its VPI headers and `libghdlvpi`. The GHDL installation used to build the plugin should be the one used for the simulations.

## License

[GNU General Public License, version 3](LICENSE), with the [PySysLink Plugin Exception](PLUGIN_EXCEPTION.md): the plugins that
add blocks to PySysLink can have any license, also a proprietary one.
