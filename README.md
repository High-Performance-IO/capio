# CAPIO: Cross-Application Programmable I/O

CAPIO is a middleware aimed at injecting streaming capabilities into workflow steps without changing the application
codebase, and at speeding up their bursts of writes. It has been proven to work with C/C++ binaries, Fortran, Java,
Python, and Bash.

[![codecov](https://codecov.io/gh/High-Performance-IO/capio/graph/badge.svg?token=6ATRB5VJO3)](https://codecov.io/gh/High-Performance-IO/capio)
![CI-Tests](https://github.com/High-Performance-IO/capio/actions/workflows/ci-tests.yaml/badge.svg)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://raw.githubusercontent.com/High-Performance-IO/capio/master/LICENSE)

Supported architectures:

- ![x86_64](https://img.shields.io/badge/Linux_x86__64_/_amd64-supported-50C878.svg)
- ![ARM64](https://img.shields.io/badge/Linux_ARM64_/_aarch64-supported-50C878.svg)
- ![RISC-V](https://img.shields.io/badge/Linux_RISC--V_(riscv64)-in_progress-orange.svg)

- ![macOS](https://img.shields.io/badge/macOS_(Apple_silicon)-Experimental_(only_through_PyCAPIO)-purple.svg)

## How it works

One `capio_server` runs on each node. Each application is started with a CAPIO library preloaded, which catches the
system calls on the files below `CAPIO_DIR`. A [CAPIO-CL](https://github.com/High-Performance-IO/CAPIO-CL) file says
which step produces and consumes each file, and when its data can be consumed. The files are kept in the memory of the
servers (`libcapio_posix.so`) or on a shared file system (`libcapio_posix_fs.so`).

## Installation

With [Spack](https://github.com/High-Performance-IO/hpio-spack), with the
[`alphaunito/capio`](https://hub.docker.com/r/alphaunito/capio) Docker image, or from source (Linux, CMake and a C++17
compiler):

```bash
git clone https://github.com/High-Performance-IO/capio.git capio && cd capio
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build
sudo ldconfig
```

## Quick start

Describe the workflow in a CAPIO-CL file, `conf.json`. Here `reader` can read `file0.dat` as soon as `writer` closes
it, and `file1.dat` once `writer` terminates:

```json
{
  "name": "my_workflow",
  "IO_Graph": [
    {
      "name": "writer",
      "input_stream": [],
      "output_stream": ["file0.dat", "file1.dat"],
      "streaming": [
        { "name": ["file0.dat"], "committed": "on_close" },
        { "name": ["file1.dat"], "committed": "on_termination" }
      ]
    },
    {
      "name": "reader",
      "input_stream": ["file0.dat", "file1.dat"],
      "output_stream": []
    }
  ]
}
```

Start one server per node:

```bash
capio_server -o capiocl.config_path=conf.json
```

Then start each step with the library preloaded:

```bash
CAPIO_DIR=your_capiodir          \
CAPIO_WORKFLOW_NAME=my_workflow  \
CAPIO_APP_NAME=writer            \
LD_PRELOAD=libcapio_posix.so     \
./your_app <args>
```

> [!IMPORTANT]
> CAPIO 2.0 is not a drop-in replacement for 1.0: see [upgrading](https://capio.hpc4ai.it/docs/capio_limitations.html).

## Documentation

The [manual](https://capio.hpc4ai.it/docs/) covers all the CAPIO components, for the latest releases and for the development versions:

- [User guide](https://capio.hpc4ai.it/docs/capio_user.html): concepts, installation, configuration and known limitations
- [Developer guide](https://capio.hpc4ai.it/docs/capio_developer.html): architecture, tests, CI and source code reference

Its pages are in [capio-tools](https://github.com/High-Performance-IO/capio-tools/tree/master/manual), which also has a
monitor of the running workflows and editors for the configuration files. To report a bug or ask for help,
[open an issue](https://github.com/High-Performance-IO/capio/issues/new).

## CAPIO team

- Marco Edoardo Santimaria – <marcoedoardo.santimaria@unito.it> (Designer & Maintainer)
- Iacopo Colonnelli – <iacopo.colonnelli@unito.it> (Workflow Support & Maintainer)
- Massimo Torquati – <massimo.torquati@unipi.it> (Designer)
- Marco Aldinucci – <marco.aldinucci@unito.it> (Designer)

Former members:

- Alberto Riccardo Martinelli – <albertoriccardo.martinelli@unito.it> (Designer & Maintainer)

## Publications

- [![CAPIO methodology](https://img.shields.io/badge/CAPIO%20Methodology%20(Use%20this%20to%20cite%20CAPIO)-10.1016/j.future.2025.108159-%23cc5500?logo=doi&logoColor=white&labelColor=2b2b2b)](http://dx.doi.org/10.1016/j.future.2025.108159)
- [![CAPIO middleware](https://img.shields.io/badge/HiPC%202023%20Paper-10.1109/HiPC58850.2023.00031-%23cc5500?logo=doi&logoColor=white&labelColor=2b2b2b)](http://dx.doi.org/10.1109/HiPC58850.2023.00031)
- [![CAPIO-CL](https://img.shields.io/badge/CAPIO--CL-10.1007/s10766--025--00789--0-%23cc5500?logo=doi&logoColor=white&labelColor=2b2b2b)](https://doi.org/10.1007/s10766-025-00789-0)

> [!WARNING]
> macOS support is experimental: only `capio_server` is built (no POSIX library), and it is not meant for production.
