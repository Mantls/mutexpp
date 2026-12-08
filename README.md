# mutexp

Mutex<T> akin to rust's Mutex.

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


## Usage 

```cpp
mutexp::Mutex<std::unordered_map<std::string, int>> guarded;
{
  auto guard = guarded.lock(); // MutexGuard takes the lock
  auto &map = guard.get();
  map["a"] = 1;
  map["b"] = 2;
} // MutexGuard goes out of scope and releases the lock
```
