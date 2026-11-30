// Stem adapter cap: presses onto a Kailh Box / MX cross stem and gives the original
// Shantyman key something to push on. Its skirt is the hard stop: at full press it lands on
// the switch housing, so the original key travels about 3 mm and stays proud of the panel.
// Print upright in PETG, 0.12-0.16 mm layers. Print one first and test the fit.
//
// MEASURE FIRST and replace these placeholders:
style          = "pad";   // "pad": original key presses on a flat pad
                          // "socket": original key's plunger slips into a pocket
pusher_h       = 8.0;     // from cap top (socket face) to where the original key touches it
pad_d          = 10.0;    // pad diameter ("pad" style)
plunger_w      = 4.0;     // original key plunger cross-section ("socket" style)
plunger_d      = 3.0;
pocket_depth   = 4.0;

// Switch geometry (Kailh Box and MX share the cross; check with calipers)
stem_above_housing = 3.6; // stem top above the switch housing top, at rest
travel_stop        = 3.0; // wanted travel before the skirt hits the housing
cross_arm_len      = 4.10;
cross_arm_w        = 1.17;
cross_depth        = 3.6;
fit                = 0.10; // extra clearance per side on the cross; raise if too tight

// Cap body
body_d         = 7.2;     // round, so it can't bind on the Box switch's square collar
skirt_d        = 11.0;    // the hard-stop ring
skirt_wall     = 1.2;

$fn = 64;

skirt_len = stem_above_housing - travel_stop;  // how far the skirt reaches below the stem top
assert(skirt_len >= 0, "travel_stop must be <= stem_above_housing");

module cross_hole() {
  for (r = [0, 90]) rotate(r)
    cube([cross_arm_len + 2 * fit, cross_arm_w + 2 * fit, 2 * cross_depth + 0.2], center = true);
}

difference() {
  union() {
    // socket body around the stem
    translate([0, 0, 0]) cylinder(d = body_d, h = cross_depth + 1.2);
    // hard-stop skirt hangs below the socket face by skirt_len
    translate([0, 0, -skirt_len])
      difference() {
        cylinder(d = skirt_d, h = skirt_len + 1.2);
        translate([0, 0, -0.01]) cylinder(d = skirt_d - 2 * skirt_wall, h = skirt_len + 0.01);
      }
    // pusher
    translate([0, 0, cross_depth + 1.2]) {
      if (style == "pad") {
        cylinder(d = 5.0, h = pusher_h - 1.2);
        translate([0, 0, pusher_h - 1.2]) cylinder(d1 = 5.0, d2 = pad_d, h = 1.2);
        translate([0, 0, pusher_h]) cylinder(d = pad_d, h = 1.0);
      } else {
        cylinder(d = max(plunger_w, plunger_d) + 3.2, h = pusher_h + 1.0);
      }
    }
  }
  // cross socket opening at the bottom face (z = 0)
  translate([0, 0, 0]) cross_hole();
  // plunger pocket
  if (style == "socket")
    translate([0, 0, cross_depth + 1.2 + pusher_h + 1.0 - pocket_depth])
      translate([-(plunger_w + 2 * fit) / 2, -(plunger_d + 2 * fit) / 2, 0])
        cube([plunger_w + 2 * fit, plunger_d + 2 * fit, pocket_depth + 0.1]);
}

echo(str("Skirt reaches ", skirt_len, " mm below the stem top: hard stop at ", travel_stop, " mm"));
