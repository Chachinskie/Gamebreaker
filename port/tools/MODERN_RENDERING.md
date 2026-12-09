# Modern rendering milestone

Opt-in mode 5 uses approximate sRGB/linear-light material shading for the five curated material classes, preserving the legacy scene illumination where validated animated normals are unavailable. Mode 3 contact shading uses two depth-sampling scales. Neither mode replaces meshes, implements physical light transport, nor provides independent normal/roughness maps. Previous modes remain selectable.

From the repository root:
```cmd
git pull --ff-only && powershell -NoProfile -ExecutionPolicy Bypass -File port\tools\modern_test.ps1
```
Play a match, capture screenshots and note FPS, then close the game. The script builds, launches, and writes ai_output/modern_diagnostics.txt. If needed, use -Profile Baseline to compare modes 4/1 or -SkipBuild to avoid rebuilding.

Optional custom registry: create remaster_mods/materials.txt. One 16-digit hex texture fingerprint and class per line, separated by whitespace. Lines starting with # are comments; last duplicate wins. Classes: 0 disabled, 1 skin, 2 cloth, 3 ball, 4 equipment, 5 environment. Registry is read once, when mode 5 initializes. Classification only applies to existing replacement textures; it is not a character import system.

Normal-compatible GPU draw counters are program matches, not proof that every pixel has a valid normal. Runtime diagnostics should be checked for GPU shader compilation, fallback, DLAA evaluation, and contact pass activation.
