# 3D-printed parts

Parametric OpenSCAD models. Open a `.scad` file in [OpenSCAD](https://openscad.org/), change the
values at the top to your measurements, press F6 to render, then **File → Export → STL**.
The `.stl` files here are built from the placeholder values: **measure before printing for real.**

![Switch plate, stem cap, encoder bracket](preview.png)

| File | Part | Qty | Measure first |
|---|---|---|---|
| `switch_plate.scad` | Plate for 5 Kailh Box switches behind the key bank | 1 | `key_pitch` (key centre spacing), `key_offset_y` |
| `stem_cap.scad` | Adapter from the switch stem to the original key; skirt is the ~3 mm hard stop | 5 + spares | `pusher_h`, `style` (pad or socket), `stem_above_housing` |
| `encoder_bracket.scad` | Holds an EC11 encoder in line with an original knob shaft | 4 | `shaft_height`, `tab_offset` |

Print in PETG. Plate: flat, 100% infill around the cutouts. Stem caps: upright, 0.12–0.16 mm
layers; print one, check it presses onto a switch snugly (raise or lower `fit`), then print
the rest. Brackets: base flat on the bed.

Command line:

```
openscad -o switch_plate.stl -D key_pitch=24.5 switch_plate.scad
openscad -o stem_cap.stl -D 'style="socket"' -D pusher_h=9 stem_cap.scad
```
