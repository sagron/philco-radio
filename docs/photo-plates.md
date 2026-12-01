# Photo plates for the visualizers

The fireplace, Christmas fireplace, Christmas tree and menorah visualizers can sit on a real photo (or a short looping video), called a *plate*. Everything that moves is still drawn live and follows the music:

- **Fireplace:** the flames, sparks and firelight on the room.
- **Christmas fireplace and tree:** the bulbs twinkle.
- **Menorah:** the candle flames, with the right count for the night.
- **Hidden extras:** Santa's boots, the dreidel, and Santa crossing the window.

Without a plate, each scene falls back to the painted version.

## Where plates live

The display looks for plates in two places, in this order:

1. `plates/` beside the display page. This is for a display app that bundles them on the tablet itself, so they cost the radio nothing and can be large, including video.
2. `vis/plates/` on the radio. The radio's file storage has about 1 MB free, enough for 4–6 well-compressed photos. Video won't fit there.

A page can override the list with `window.SHANTYMAN_PLATES = ['https://…/', 'plates/']`. Add `?plates=0` to the display address to force the painted scenes.

## Files

Each plate needs a `<id>.json` file, plus the image or video it names. The ids are `fireplace`, `fireplace-xmas`, `xmas-tree` and `menorah`. All positions are fractions (0–1) of the picture.

```json
{
  "image": "fireplace.jpg",          // or "video": "fireplace.mp4" (muted loop)
  "credit": "Photographer, source URL",
  "license": "CC0",
  "focus": [0.5, 0.55],              // point kept centred as the camera drifts
  "drift": 1,                        // 0 or false for a locked-off camera
  "ambient": 0.4,                    // how much of the room shows away from the light (0 dark … 1 full)

  "firebox": [0.3, 0.45, 0.4, 0.4],  // fireplace: the opening, as x, y, w, h
  "fuel": 0.85,                      // fireplace: where the log tops are, down the opening
  "boxDark": 0.35,                   // fireplace: dims the photo's own fire so the live flames lead

  "lights": "auto",                  // tree, garland: find the bulbs in the photo, or [[u,v],…]
  "lightsIn": [0.25, 0.1, 0.5, 0.8], // where to look for them
  "star": [0.5, 0.08],               // tree topper glow
  "window": [0.1, 0.1, 0.2, 0.3],    // sky for the Santa surprise

  "wicks": [[u,v], … 9 points],      // menorah: wick tips, left to right
  "shamash": 4,                      // which of the nine is the shamash
  "flame": 0.05                      // flame height, as a fraction of the picture's height
}
```

(The comments are for explanation only. Real JSON can't contain comments.)

## Choosing photos

- **Unlit is best.** Pick a cold fireplace, a menorah with fresh candles, or a tree with its lights in the photo. The fire and candle flames are drawn live, so a photo with flames already in it shows a frozen fire under the moving one. `boxDark` hides some of that, but an unlit hearth looks far better.
- **Landscape, at least 1920 px wide, low and warm light, nothing in the lower-left corner.** The track title sits in the lower left.
- **Compress to about 150–250 KB** (JPEG, quality ~75) for the radio. Larger files are fine in an app.
- **Licence must allow use in a product:** CC0 or public domain only. "Free to use" stock sites have their own licences, and Unsplash photos are CC0 only if published before 5 June 2017. Put the credit and licence in the JSON, and list it in `CREDITS` below.
- **Your own photos are the best option.** Shoot your fireplace, tree and menorah on a tripod with the room lights low. You own those outright, and they'll match the radio's home.

## Shortlist (Wikimedia Commons, licence checked on each page)

| Scene | File | Licence | Notes |
|---|---|---|---|
| Fireplace (unlit) | Fireplace – Turkish Smoking Room – Strawberry Hill House – DSC07962.jpg | Public domain | Historic unlit fireplace; would need firebox coordinates |
| Fireplace | Stoking-the-fire.JPG | CC0 | Portrait 1224×1632; lit |
| Fireplace | Fireplace Burning.jpg | Public domain | Brick, lit; only 971×730 |
| Christmas fireplace | 047 Stockings hung above fireplace – USACE-p15141coll5-9512.jpeg | *Check:* US Army Corps of Engineers work, likely public domain | 8140×5844 |
| Tree | Xmas4 (Unsplash).jpg | CC0 (pre-2017 Unsplash) | Tree with fairy lights |
| Tree | Beaulieu Christmas Trees (Unsplash).jpg | CC0 (pre-2017 Unsplash) | Two lit trees, 4000×3037 |
| Tree | White Christmas Tree Lights at Night.jpg | CC0 | Outdoor plaza tree |
| Menorah (unlit) | Hanukkah menorah, Russia, 1890, brass, NMAJH.JPG | CC0 | Museum piece; would need wick coordinates |
| Menorah (unlit) | Hanukkah menorah, 1864, Hungarian Jewish Museum.jpg | Public domain | Museum piece |
| Menorah | Hanukkah candles and latkes.jpg | CC0 | All eight lit, so it can't show the night count |

## CREDITS

None shipped yet.
