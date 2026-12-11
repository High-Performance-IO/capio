# Development

## Run the tests

Build with the tests, and install them next to CAPIO:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DCAPIO_BUILD_TESTS=ON -DCAPIO_LOG=ON
cmake --build build -j$(nproc)
sudo cmake --install build
sudo ldconfig
```

The unit tests of the client and of the server, and the file system streaming tests, run on their own:

```bash
CAPIO_DIR=/tmp capio_posix_unit_tests
CAPIO_DIR=/tmp capio_server_unit_tests
capio_fs_streaming_tests
```

The system call tests run preloaded, with a server:

```bash
mkdir -p /tmp/capio && cd /tmp/capio
echo '{"name": "CAPIO", "IO_Graph": [], "exclude": ["/aNonExistingFile", "/"]}' > test_config.json
capio_server -o capiocl.config_path=test_config.json &
sleep 5
CAPIO_DIR=/tmp/capio LD_PRELOAD=libcapio_posix.so capio_syscall_unit_tests
kill %1
```

The multinode tests run in containers, see [`capio/tests/integration`](https://github.com/High-Performance-IO/capio/tree/master/capio/tests/integration):

```bash
docker build --build-arg CAPIO_BUILD_TESTS=ON --build-arg CMAKE_BUILD_TYPE=Debug \
  --build-arg ENABLE_COVERAGE=ON --target coverage --tag alphaunito/capio:multinode .
cd capio/tests/integration
docker compose up --abort-on-container-failure
docker compose down -v
```

## Code style

C++ sources are formatted with `clang-format` 23.1.5 and the `.clang-format` file of the repository, and spelling is
checked with [codespell](https://github.com/codespell-project/codespell).

## Documentation

The source code documentation is generated with Doxygen (1.9.8 or newer), using the
[doxygen-awesome-css](https://github.com/jothepro/doxygen-awesome-css) theme:

```bash
cd doxy
git clone --depth 1 --branch v2.5.0 https://github.com/jothepro/doxygen-awesome-css.git theme
doxygen Doxyfile
```

The HTML output is written to `doxy/html`. CI fails on any Doxygen warning.

## Continuous integration and releases

The [CI pipeline](https://github.com/High-Performance-IO/capio/actions/workflows/ci-tests.yaml) runs in stages, and a
failure stops the stages that follow:

1. Unit tests on every supported compiler, tests in the Docker image, and multinode tests
2. Upload of the coverage reports to Codecov
3. `clang-format` and `codespell` checks
4. Doxygen build, tests with sanitizers, and the memory allocator benchmark
5. Release, on pushes to `master` only

The code is built and tested only when a pull request or a push changes C or C++ code (not just its comments), CMake
files, the `Dockerfile` or other files under `capio/`. Otherwise, for example for documentation or workflow changes,
only the format, spelling and Doxygen checks run. `scripts/code_changed.sh <base> <head>` tells which case applies.

A release is made from the version in `CMakeLists.txt`, if there is no tag for it yet. A version with a suffix
(`CAPIO_VERSION_SUFFIX`, such as `-alpha.1`) becomes a GitHub pre-release; a version without it becomes a release, and
its Docker image is pushed and the Doxygen documentation is deployed to <https://capio.hpc4ai.it/capio/>, using the
SSH key in the `CAPIO_DOC_DEPLOY_KEY` secret.
