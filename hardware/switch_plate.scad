// Shantyman pushbutton switch plate — holds 5 Kailh Box switches (MX footprint) behind the
// original key bank. Print in PETG, 100% infill near the cutouts, cutouts facing up.
//
// MEASURE FIRST (plan Phase 2.4) and replace these placeholders:
key_count      = 5;
key_pitch      = 25.0;   // centre-to-centre spacing of the original keys (mm)
key_offset_y   = 0;      // shift switch row up/down relative to the mounting holes (mm)

// Plate
plate_t        = 1.5;    // MX switches clip into a 1.5 mm plate
cutout         = 14.0;   // MX square cutout; use 14.1 if your printer runs tight
edge_margin    = 8.0;    // plate beyond the outer switches
plate_h        = 26.0;   // plate height (top to bottom)
corner_r       = 2.0;

// Stiffening ribs on the back, between switches (keep clear of the switch clips)
rib_h          = 4.0;    // rib depth behind the plate
rib_w          = 2.0;
clip_clear     = 1.6;    // clearance around each cutout for the switch clips

// Mounting: slotted M3 holes at each end, so the plate can be slid left/right/up/down
// to line the switches up with the original keys.
mount_d        = 3.4;    // M3 clearance
slot_len       = 6.0;    // adjustment travel
mount_inset    = 4.5;    // hole centre from plate end

$fn = 48;

plate_w = (key_count - 1) * key_pitch + cutout + 2 * edge_margin + 2 * (mount_inset + slot_len / 2);

module rounded_rect(w, h, r) {
  offset(r) offset(-r) square([w, h], center = true);
}

module slot(len, d) {
  hull() for (x = [-len / 2, len / 2]) translate([x, 0]) circle(d = d);
}

module plate2d() {
  difference() {
    rounded_rect(plate_w, plate_h, corner_r);
    // switch cutouts
    for (i = [0 : key_count - 1])
      translate([(i - (key_count - 1) / 2) * key_pitch, key_offset_y])
        square(cutout, center = true);
    // mounting slots (horizontal) at each end
    for (s = [-1, 1])
      translate([s * (plate_w / 2 - mount_inset - slot_len / 2), 0]) slot(slot_len, mount_d);
  }
}

module ribs() {
  // vertical ribs midway between switches, plus top and bottom rails clear of the clips
  span = (key_count - 1) * key_pitch + cutout;
  for (i = [0 : key_count - 2]) {
    x = (i + 0.5 - (key_count - 1) / 2) * key_pitch;
    gap = key_pitch - cutout - 2 * clip_clear;
    if (gap >= rib_w)
      translate([x - rib_w / 2, -plate_h / 2 + 1, -rib_h]) cube([rib_w, plate_h - 2, rib_h]);
  }
  for (s = [-1, 1]) {
    y = s * (cutout / 2 + clip_clear + rib_w / 2) + key_offset_y;
    if (abs(y) + rib_w / 2 < plate_h / 2 - 0.5)
      translate([-span / 2, y - rib_w / 2, -rib_h]) cube([span, rib_w, rib_h]);
  }
}

union() {
  linear_extrude(plate_t) plate2d();
  ribs();
}

echo(str("Plate size: ", plate_w, " x ", plate_h, " mm"));
