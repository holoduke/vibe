# motion-bricks.cpp and NVIDIA's MotionBricks weights

What runs NVIDIA's MotionBricks model (github.com/NVlabs/motionbricks, weights `nvidia/MotionBricks` on Hugging Face)
inside the game: the C/C++ GGML port motion-bricks.cpp by LocalAI (github.com/localai-org/motion-bricks.cpp,
Apache-2.0, `LICENSE-motion-bricks.cpp.txt`). Fetched at configure time by CMakeLists.txt ("MotionBricks"), not
copied here. The game's side: `src/anim/mbricks_*`, `docs/animation/motionbricks.md`.

- **Pins**: motion-bricks.cpp `5d84b64e756c5a5241ee419f0afec4c1ad32c541` (2026-11-23); GGML
  `076861cdfcc5b37ffbbcaa392513786bce9d5b70`. The port's own GGML pin (`0a249dd4`) no longer exists upstream
  ("not our ref"); 076861cd is the last GGML commit before `ggml_mul_mat_set_prec`, which the port calls, was pruned
  (GGML 5f295554, "ggml : prune").
- **Our fixes**: one - `src/soma.hpp` uses `std::span` without `#include <span>` (GCC brings it in, MSVC does not):
  CMake force-includes `<span>` for the port's library instead of patching its file.
- **Built**: CPU backend only (AVX2/FMA/F16C, GGML's own thread pool, no OpenMP), static into vibe.exe; Vulkan off.
- **Weights**: not in git (0.72 GB). `tools/anim/mbricks_weights.sh` downloads NVIDIA's SOMA SafeTensors at the
  revision the port pins (its `reference/fetch_soma.py`: sizes and SHA-256 checked) and converts them with the port's
  `scripts/convert_soma_to_gguf.py` into `assets/mbricks/` (git-ignored), with `NVIDIA_Open_Model_Agreement.txt`
  and `NOTICE.txt`. `tools/release/stage.sh` ships that folder.
- **Licence of the weights**: the NVIDIA Open Model Agreement (`NVIDIA_Open_Model_Agreement.txt`): "Works are
  commercially usable. You are free to create and distribute Derivative Works." Redistribution: the Agreement's text
  goes with them, the notices stay, and "Licensed by NVIDIA Corporation under the NVIDIA Open Model Agreement."
  NVIDIA's sample motion clips (NVIDIA Sample Data Evaluation License: internal evaluation only) are NOT used:
  the targets come from the game's own clips.
