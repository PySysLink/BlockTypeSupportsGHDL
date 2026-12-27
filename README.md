# BlockTypeSupportsGHDL

PySysLink block type support for VHDL designs simulated with GHDL. The design
runs in its own GHDL process, that is connected with the block through a VPI
module and a socket.

## Requirements and build

- Linux, CMake, a C++17 compiler, and an installed PySysLinkBase package.
- GHDL with its VPI headers and `libghdlvpi`. The GHDL installation used to
  build the plugin should be the one used for the simulations.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build
```

## Toolkit high-level block

The installed `toolkit_ghdl_plugin` adds a `GHDL` high-level block that only
needs the VHDL files. It analyzes and elaborates them in the folder
`build/ghdl` next to the `.pslk` file each time that the system is compiled, and
its ports are the ones of the entity, in the same order.

| Property | Meaning |
| --- | --- |
| `VhdlFiles` | VHDL files, in the order in which they have to be analyzed. |
| `TopEntity` | Top entity. By default, the last entity of the last file. |
| `Generics` | Values for the generics of the top entity, like `WIDTH=8`. |
| `VhdlStandard` | `93`, `02`, `08` (default) or `19`. |
| `ClockPort` | Clock of the design, `clk` by default. |
| `ResetPort` | Optional reset, only used at the beginning of the simulation. |
| `ResetActiveLevel` | `true` if the reset is active at high level. |
| `ResetCycles` | Number of clock cycles with the reset active. |
| `SampleTime` | Period of the clock in seconds; `-1` inherits a discrete one. |

The clock and the reset are not ports of the block.

## Ports

| VHDL type | Signal of PySysLink |
| --- | --- |
| `boolean`, `bit`, `std_logic`, `std_ulogic` | `bool` |
| `bit_vector`, `std_logic_vector`, `std_ulogic_vector` | `matrix<bool>` with one row, and the bits in the order in which VHDL writes them |
| `unsigned` | `double` |
| `signed`, `integer`, `natural`, `positive` | `double` |

The numeric inputs are rounded to the nearest integer. A value that does not fit
in the port is an error, so use a `Saturation` block before if it can happen.
Numeric ports can have up to 53 bits, the integers that a `double` can represent.

`inout` ports, `real` ports, records and other arrays are not supported. Write a
wrapper entity for the designs that have them.

## Timing

Each sample is a clock cycle. The inputs of a sample are applied before the
rising edge, and the outputs at the next sample are the ones after that edge. So:

- A registered input appears at the output one sample later, like in a unit
  delay.
- An output that depends on an input without a register has a delay of one
  sample too, because the block has no direct feedthrough.
- The first outputs are the ones after the reset, or the initial values if there
  is no reset.

An output with bits that are not 0 or 1 is an error, except at the first sample,
where the registers can be waiting for the first edge (these bits are 0). To
avoid it, use a reset or give initial values to the registers.

The messages that the design prints with `report` and `assert` appear in the log
of the simulation, and an assertion with the severity `failure` stops it.

## Low-level block

The low-level block uses a design that is already elaborated:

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
