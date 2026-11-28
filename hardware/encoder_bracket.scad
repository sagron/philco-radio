// Encoder bracket: holds an EC11 rotary encoder in line with an original knob shaft.
// The encoder's threaded bushing goes through the upright face; the base screws to the
// mounting board with slotted holes so it can slide into line, and a shaft coupler joins
// the encoder shaft to the original knob shaft. Print in PETG, base flat on the bed.
//
// MEASURE FIRST and replace these placeholders:
shaft_height   = 30.0;   // original knob shaft centre above the mounting surface (mm)
face_w         = 28.0;   // upright face width

// EC11 encoder
bushing_d      = 7.2;    // M7 x 0.75 threaded bushing + clearance
tab            = true;   // anti-rotation tab slot (or snip the tab off and set false)
tab_offset     = 7.8;    // tab centre from shaft centre — check your encoder with calipers
tab_w          = 1.3;
tab_h          = 2.6;

// Bracket
face_t         = 2.4;    // the EC11 nut needs a thin face: bushing thread is short
base_t         = 4.0;
base_depth     = 26.0;   // front-to-back
slot_len       = 8.0;    // front-to-back adjustment
screw_d        = 3.4;    // M3 or #4 wood screw
gusset_t       = 3.0;

$fn = 48;

face_h = shaft_height + 14;  // face reaches above the shaft by enough for the encoder body

module slot2d(len, d) { hull() for (y = [0, len]) translate([0, y]) circle(d = d); }

difference() {
  union() {
    // base
    translate([-face_w / 2, 0, 0]) cube([face_w, base_depth, base_t]);
    // upright face at the front edge
    translate([-face_w / 2, 0, 0]) cube([face_w, face_t, face_h]);
    // gussets
    for (x = [-face_w / 2, face_w / 2 - gusset_t])
      translate([x, face_t, base_t])
        rotate([90, 0, 90])
          linear_extrude(gusset_t)
            polygon([[0, 0], [base_depth - face_t - 2, 0], [0, min(face_h - base_t - 2, 18)]]);
  }
  // bushing hole
  translate([0, -0.1, shaft_height]) rotate([-90, 0, 0]) cylinder(d = bushing_d, h = face_t + 0.2);
  // anti-rotation tab slot (above the shaft)
  if (tab)
    translate([-tab_w / 2, -0.1, shaft_height + tab_offset - tab_h / 2])
      cube([tab_w, face_t + 0.2, tab_h]);
  // slotted mounting holes, behind the gussets' reach
  for (x = [-face_w / 4, face_w / 4])
    translate([x, base_depth - slot_len - 4, -0.1])
      linear_extrude(base_t + 0.2) slot2d(slot_len, screw_d);
}

echo(str("Shaft centre at ", shaft_height, " mm; face ", face_w, " x ", face_h, " mm"));
