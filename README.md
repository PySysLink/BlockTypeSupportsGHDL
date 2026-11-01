# PySysLink GHDL block support

This plugin connects a PySysLink discrete-time block to a GHDL VHDL design.
The design is simulated in a child GHDL process; the plugin communicates with
it through a VPI bridge and a private Unix-domain socket. GHDL remains
responsible for HDL event scheduling and simulation.

## Requirements and build

- Linux, CMake, a C++17 compiler, and an installed PySysLinkBase package.
- A system GHDL installation with VPI headers and `libghdlvpi`.
- The GHDL installation used to build the plugin should match the runtime GHDL
  installation.

Configure and build this directory with CMake, providing
`CMAKE_PREFIX_PATH` if PySysLinkBase is not in a standard package location.
The GHDL source tree is not used by this build. With `BUILD_TESTING` enabled,
the CTest integration test analyzes its VHDL fixture and exercises reset,
clocked scalar input, and boolean-vector input/output.

## Preparing a design

Analyze a VHDL project once, using GHDL and a work directory that will remain
available to the simulation:

```sh
ghdl -a --std=08 --workdir=/path/to/work design.vhd
ghdl -e --std=08 --workdir=/path/to/work top_entity
```

For GHDL backends that generate standalone executables, elaborate the top entity
and configure the generated executable as `SimulationExecutable`; leave
`SimulationArguments` empty. Alternatively, configure the `ghdl` command as
`SimulationExecutable` and provide `-r` (or `--elab-run`), any required standard
and work-directory options, and the top entity in `SimulationArguments`, for
example `["-r", "--std=08", "--workdir=/path/to/work", "top_entity"]`.
`SimulationArguments` cannot be empty when `SimulationExecutable` is the GHDL
command. The plugin appends the VPI bridge option to either invocation.
Arguments are passed directly to the executable without a shell.

## Block configuration

The GHDL block has the following configuration values:

| Value | Meaning |
| --- | --- |
| `SimulationExecutable` | Prebuilt simulation executable or GHDL command. |
| `SimulationArguments` | GHDL run arguments; empty only for a standalone executable. |
| `TopEntity` | Top-level VHDL entity name. |
| `ClockPort` | One-bit input port driven as the block clock. |
| `ResetPort` | Optional one-bit input port used only for startup reset. |
| `ResetActiveLevel` | Reset polarity (`true` for active high). |
| `ResetCycles` | Number of startup clock cycles held in reset. |
| `BooleanInputs` | Scalar boolean input port names. |
| `BooleanVectorInputs` | Boolean vector input port names. |
| `BooleanOutputs` | Scalar boolean output port names. |
| `BooleanVectorOutputs` | Boolean vector output port names. |
| `VpiLibraryPath` | Optional explicit path to the built VPI bridge. |
| `SampleTime` | Clock period in seconds; `-1` inherits a discrete period. |

Ports are ordered as configured: scalar boolean inputs followed by boolean
vector inputs, and scalar boolean outputs followed by boolean vector outputs.
Vector widths are discovered from the elaborated design when the block starts;
each PySysLink vector port must be a one-row `matrix<bool>` whose column count
matches its configured VHDL port width. The supported VHDL ports are one-bit
`boolean`, `bit`, or `std_logic` signals and
one-dimensional `bit_vector` or `std_logic_vector` ports. GHDL's VPI interface
does not support driving or reading VHDL `boolean_vector` values. Unresolved
output values are reported as simulation errors.

`SampleTime` is the complete clock period. Each discrete block computation
updates inputs, waits for the rising clock edge and HDL delta cycles, then
returns the current outputs. When reset is configured, its startup cycles run
before the first block computation and are not exposed as ordinary PySysLink
inputs. Do not list the clock or reset in the ordinary input configuration.

The default VPI bridge path is resolved next to the installed support library;
`VpiLibraryPath` is available for custom build and test layouts.
