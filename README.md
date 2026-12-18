# Software Rasterizer

A **software rasterizer** implementing some rasterization techniques.
Designed to explore low-level rendering pipelines, CPU rasterization, and tiled framebuffer layouts...

---

## Features

- **Tile-Based Rasterization** – Processes geometry in 16×16 pixel tiles for efficient screen-space rendering.
- **Fixed-Point Rasterization** – Uses 28.4 fixed-point coordinates for precise subpixel triangle coverage.
- **Half-Space Edge Functions** – Implements integer edge equations with the top-left fill rule.
- **Hierarchical Tile Culling** – Classifies tiles as outside, partially covered, or fully covered to skip unnecessary pixel tests.
- **Morton-Order Framebuffer** – Uses Z-order pixel indexing to improve spatial memory locality.
- **Multithreaded Rendering** – Parallelizes vertex processing, triangle binning, and tile rasterization.
- **Perspective-Correct Interpolation** – Reconstructs texture coordinates and vertex attributes using reciprocal W.
- **Frustum Clipping & Backface Culling** – Discards invisible geometry before rasterization.
- **Derivative-Based Mipmapping** – Selects texture mip levels based on screen-space derivatives.
- **Texture Filtering** – Supports multiple texture sampling modes, including nearest-neighbor and Unreal-style filtering.
- **Bounded Triangle Export** – Uses fixed-size buffers and chunked processing to control intermediate memory usage.
- **Command-List Rendering** – Separates command recording from execution with resource lifetime tracking.
- **Debug Visualization** – Provides visualization modes for tile classification, mip levels, derivatives, depth, and wireframes.
- **AVX2 Optimizations** – Leverages SIMD instructions for CPU-side acceleration.
- **Deferred Command Recording** – Separates frame recording from execution through command lists, decoupling scene submission from rasterization.
- **Decoupled Rendering API** – Provides a high-level rendering interface that hides the underlying rasterization implementation.
- **Resource Lifetime Management** – Tracks resource references across command lists and validates their validity during execution.
- **Explicit Resource Lifetimes** – Organizes GPU-style resources into persistent, scene, and frame lifetimes, with automatic cleanup at their respective boundaries.
- **Handle-Based Resource Management** – Uses typed handles to reference buffers, textures, meshes, and pipelines without exposing raw ownership.
- **Command-List Resource Tracking** – Tracks resource references during frame recording and validates their lifetime before execution.
- **Bounded Memory Usage** – Uses fixed-capacity triangle export buffers and chunked processing to avoid unbounded intermediate allocations.
- **Allocation Reuse** – Reuses rendering buffers and intermediate storage across processing stages to reduce allocation overhead.
- **Debug Overlays & Render Stats** – Visualize performance metrics and rendering pipeline stages.
- **2D Rasterization** – Supports rendering of 2D primitives and UI elements.
---

## Screenshots

<p float="left">
  <a href="pictures/test_scene_1.jpg">
    <img src="pictures/test_scene_1.jpg" width="49%" />
  </a>
  <a href="pictures/test_scene_2.jpg">
    <img src="pictures/test_scene_2.jpg" width="49%" />
  </a>
  <a href="pictures/test_scene_1.jpg">
    <img src="pictures/test_scene_3.jpg" width="49%" />
  </a>
  <a href="pictures/test_scene_2.jpg">
    <img src="pictures/test_scene_4.jpg" width="49%" />
  </a>
</p>