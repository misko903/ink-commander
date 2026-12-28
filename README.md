# Ink Commander

A file manager with two panels for PocketBook readers. Unofficial, not affiliated with PocketBook. Trial version.

- Tests: `cmake -B build && cmake --build build && ./build/tests`
- The screens on a PC: `tools/simulator/build.sh`
- For the reader: `cmake -B build-arm -DIC_DEVICE=ON -DIC_VERSION=0.1.0 -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=<SDK-B288>/share/cmake/arm_conf.cmake && cmake --build build-arm`
- On the reader the application keeps its log in `system/config/ink-commander/log.txt` and the trash in `system/ink-commander/trash`.
