# mutexp

C++23 project built with CMake, using {fmt}, tested with GoogleTest.

## Layout

```
src/              all headers and sources; main.cpp -> `mutexp_app`, the rest -> `mutexp` library
tests/            GoogleTest tests: any `*_test.cpp` is picked up automatically
```

## Build & test

```sh
cmake --preset debug          # configure (fetches fmt + GoogleTest on first run)
cmake --build --preset debug  # build
ctest --preset debug          # run tests
./build/debug/mutexp_app      # run the app
```

Configuring writes `compile_commands.json` and symlinks it into the project root (for clangd);
it points at the most recently configured preset.

Other presets: `release`, `asan` (AddressSanitizer + UBSan), `tsan` (ThreadSanitizer).


