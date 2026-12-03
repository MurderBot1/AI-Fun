# Scene file format (`aifun-scene`, version 1)

Scenes are JSON. Save with `rtcli --save scene.json` or the app's **Scene editor → Save scene**; load with
`rtcli --load scene.json` or **Load scene**. Loading is strict: wrong types, out-of-range numbers, bad
material/texture indices, oversized arrays or malformed JSON produce an error that names the JSON path
(e.g. `$.spheres[2].material: out of range`) instead of a crash.

```json
{
  "format": "aifun-scene",
  "version": 1,
  "sky": { "top": [0.5, 0.7, 1.0], "bottom": [1, 1, 1], "intensity": 1.0 },
  "sun": { "direction": [0.3, 0.8, 0.5], "radiance": [30, 28, 24], "angularRadius": 0.05 },
  "hdri": { "path": "env.hdr", "intensity": 1.0, "yaw": 0.0 },
  "medium": { "boxMin": [-20,0,-20], "boxMax": [20,6,20], "sigmaT": 0.1, "albedo": [1,1,1], "anisotropy": 0.5 },
  "textures": [ { "type": "checker", "colorA": [1,1,1], "colorB": [0,0,0], "scale": 4 } ],
  "materials": [ { "type": "lambertian", "albedo": [0.8, 0.2, 0.2], "texture": -1 } ],
  "spheres":   [ { "center": [0, 1, 0], "radius": 1, "material": 0 } ],
  "triangles": [ [x0,y0,z0, x1,y1,z1, x2,y2,z2, material] ],
  "camera": { "position": [0,2,8], "target": [0,1,0], "fov": 40, "aperture": 0, "focus": 7 }
}
```

| Section | Notes |
|---|---|
| `materials` | Required, non-empty. `type`: `lambertian`, `metal`, `dielectric`, `emissive`. `roughness` 0..1, `ior` 1..10, `emission` for emitters, `texture` index or -1. |
| `textures` | `type`: `checker`, `noise`, `marble`, `image`. Image textures embed `width`, `height` and `data` (base64 RGB, `width*height*3` bytes). |
| `spheres` / `triangles` | Geometry as built. Boxes and planes are saved as their triangles (a triangle is one flat row of 9 coordinates + material index to keep files small). |
| `sun` | Optional. Omit for no sun. |
| `medium` | Optional homogeneous fog filling a box (omitted when off). `sigmaT` extinction per unit length, `albedo` scattered fraction per channel, `anisotropy` Henyey-Greenstein g in (-1, 1). |
| `hdri` | Optional, stored **by path**; relative paths resolve against the scene file's folder. A missing file becomes a warning and the gradient sky is used. |
| `camera` | Optional. When present it replaces the view on load. |

Floats are written with 9 significant digits and keys in sorted order, so saving the same scene twice
produces identical text, and a saved scene re-renders byte-identically.
