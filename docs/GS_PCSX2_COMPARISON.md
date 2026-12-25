# PCSX2 GS reference and framebuffer comparison

This directory's GS comparison harness has two layers.

## Address and CLUT differential (CI)

The pinned PCSX2 checkout includes `pcsx2/GS/GSTables.cpp`. The host target `pcsx360_gs_swizzle_probe` enumerates reference pixels for CT32/CT24/CT16/CT16S/T8/T4, Z formats and high-index views, then emits the implementation's address, bit width and bit lane. It also emits all supported CLUT permutation entries.

Run:

```sh
cmake -S . -B build-host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-host --parallel
ctest --test-dir build-host -R 'gs-' --output-on-failure
```

The comparison script reads the exact PCSX2 `GSTables.cpp` file and checks every reported address and palette permutation. The current CI sparse-checkout fetches this source file for that test.

## Image comparison (manual PCSX2 capture)

Generate the PCSX360 test frame:

```sh
./build-host/pcsx360_gs_frame_probe pcsx360_gs.ppm
```

CI also uploads the generated `pcsx360_gs_reference.ppm` as the `pcsx360-gs-reference-frame` artifact on each successful run. Download it from the workflow run's Artifacts section. Capture the same 640x448 test scene from PCSX2, crop/scale it to exactly 640x448, and save it as a binary PPM (P6), e.g. `pcsx2_gs.ppm`. Then run:

```sh
python3 tests/differential/compare_gs_frames.py pcsx360_gs.ppm pcsx2_gs.ppm
```

The script reports mean absolute channel error, PSNR and the fraction of pixels whose channel difference exceeds 8. The defaults are deliberately tolerant of small capture/color conversion differences. Adjust `--max-mae` and `--max-different-pixel-fraction` only after checking both images. The harness does not claim that a PCSX2 screenshot is already bundled or run in CI; a real reference capture is required for a scene-level visual verdict.

## Scope and remaining caveats

A pass in the address differential confirms the tested address map and CLUT tables only; it does not prove complete GS transfer semantics or rasterization compatibility. The image probe draws a small deterministic Gouraud triangle. Real game screenshots should be added as future test vectors once a matching PCSX2 capture and scene setup are available.
