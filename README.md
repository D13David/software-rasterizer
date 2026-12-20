
# Software Rasterizer

A CPU-based software renderer implementing modern rasterization techniques, exploring low-level rendering pipelines, memory layouts, and parallel execution.

**[Project Website & Gallery](https://d13david.github.io/)**

## Features

- **Tile-Based Rasterization** – Processes geometry in 16×16 pixel tiles.
- **Fixed-Point Rasterization** – Uses 28.4 fixed-point coordinates for subpixel precision.
- **Half-Space Edge Functions** – Integer edge equations with the top-left fill rule.
- **Hierarchical Tile Culling** – Classifies tiles as outside, partially covered, or fully covered.
- **Morton-Order Framebuffer** – Uses Z-order pixel indexing for improved spatial memory locality.
- **Multithreaded Rendering** – Parallelizes vertex processing, triangle binning, and tile rasterization.
- **Perspective-Correct Interpolation** – Reconstructs texture coordinates and vertex attributes using reciprocal W.
- **Frustum Clipping & Backface Culling** – Rejects invisible geometry before rasterization.
- **Derivative-Based Mipmapping** – Selects texture mip levels using screen-space derivatives.
- **Texture Filtering** – Supports nearest-neighbor and additional filtering modes.
- **AVX2 Optimizations** – Uses SIMD instructions for CPU-side acceleration.
- **Bounded Memory Usage** – Fixed-capacity triangle buffers, chunked processing, and allocation reuse.
- **Command-List Rendering** – Separates command recording from execution.
- **Resource Management** – Typed handles, explicit resource lifetimes, and command-list resource tracking.
- **2D Rasterization** – Supports 2D primitives and UI elements.
- **Debug Visualization** – Visualizes tile classification, mip levels, derivatives, depth, wireframes, and rendering statistics.

## Screenshots & Visualization

Explore rendered scenes and debug visualizations on the project website.

**[View Project Website](https://d13david.github.io/)**

## Build Instructions

### Requirements

- Windows
- CMake 3.25+
- Visual Studio 2026 with C++ development tools
- ClangCL toolset
- C++20
- x64 architecture
- AVX2-capable CPU (AVX2 enabled by default)

### Build

Clone the repository:

```bash
git clone https://github.com/D13David/software-rasterizer.git
cd software-rasterizer
```

Configure using the included CMake preset:

```bash
cmake --preset x64
```

Build:

```bash
# Release
cmake --build --preset x64-release

# Debug
cmake --build --preset x64-debug

# Profile
cmake --build --preset x64-profile
```

Alternatively, use the provided Windows build script:

```bat
build.cmd
build.cmd debug
build.cmd release
build.cmd profile
build.cmd all
```

The executable is generated in the corresponding build configuration directory.

## Architecture

The renderer uses a deferred command-list architecture to decouple rendering submission from execution.

Resources are referenced through typed handles and organized into explicit lifetime categories:

- **Persistent** – Resources that survive across frames.
- **Scene** – Resources associated with a scene.
- **Frame** – Temporary resources associated with a frame.

Command lists track resource references and validate their validity during execution.

Rendering workloads are parallelized across CPU threads, while reusable buffers and bounded intermediate storage help control memory consumption.

## Technical Focus

This project explores:

- CPU rasterization and GPU pipeline fundamentals.
- Fixed-point arithmetic and triangle coverage.
- Hierarchical tile classification.
- Cache-friendly memory layouts.
- Multithreading and SIMD optimization.
- Perspective-correct interpolation and texture filtering.
- Deferred execution and resource lifetime management.

---

**Repository:** [github.com/D13David/software-rasterizer](https://github.com/D13David/software-rasterizer)

**Project Website:** [d13david.github.io](https://d13david.github.io/)
