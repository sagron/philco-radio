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

## Resolution

Plates are made at **1080p (1920×1080)** and, where the photo allows, **4K (3840×2160)**. The display picks the smallest version that is still sharp on its screen: it measures in device pixels, up to 2× on high-density tablets, with 10% spare for the camera drift. It then keeps a copy resized to the screen, so a 4K photo costs no more per frame than a 1080p one.

| Version | Typical size | Where it fits |
|---|---|---|
| 1080p JPEG | 300–600 KB | radio (2–3 fit) or app |
| 4K JPEG | 1.2–3 MB | app only |
| 1080p video loop (10–20 s, H.264/VP9 ~5 Mb/s) | 6–12 MB | app only |
| 4K video loop (HEVC/AV1 ~15 Mb/s) | 20–40 MB | app only |

`tools/make-plate.py` makes them from an original photo. It crops to 16:9 around a focus point, writes `-1080.jpg` and `-4k.jpg`, and converts your marked positions into the plate JSON. It refuses anything under 1920 px wide after the crop.

```
tools/make-plate.py fireplace original.jpg --focus 0.5 0.55 --credit "Name, URL" --license CC0 \
    --firebox 0.31 0.48 0.38 0.36 --fuel 0.85
```

## Choosing photos

- **Unlit is best.** Pick a cold fireplace, a menorah with fresh candles, or a tree with its lights in the photo. The fire and candle flames are drawn live, so a photo with flames already in it shows a frozen fire under the moving one. `boxDark` hides some of that, but an unlit hearth looks far better.
- **High resolution only.** At least 1920×1080 after a 16:9 crop. For 4K the original must be at least 3840 wide (a 4000×3000 camera photo crops to 4000×2250).
- **Landscape, low warm light, nothing important in the lower-left corner,** where the track title sits.
- **Licence must allow use in a product:**
  - CC0 or public domain, or
  - CC BY, provided the credit is shown (in the JSON and in `CREDITS` below).

  Avoid CC BY-SA (share-alike) and "free to use" stock licences. Unsplash photos are CC0 only if published before 5 June 2017.
- **Your own photos are the best option.** Shoot your fireplace, tree and menorah with a modern phone or camera on a tripod, room lights low. That gives 4K or more, and you own it outright.

## Shortlist: high resolution only (Wikimedia Commons)

Licences were read from each file page in search results. Mark anything mentioned with *check* as verified before shipping.

| Scene | File | Size | Licence | Notes |
|---|---|---|---|---|
| Fireplace (unlit) | Stone fireplace in homestead cabin (cf69694f-….JPG) | 4000×3000 → 4K | *check:* National Park Service, normally public domain | Log cabin, grey stone; strong unlit candidate |
| Fireplace | Fire, Fireplace, Rostov-on-Don, Russia.jpg | 4912×3264 → 4K | CC BY 4.0 (credit Vyacheslav Argenberg) | Lit wood fire |
| Fireplace | Fireplace, Wood fire, Rostov-on-Don, Russia.jpg | 4774×3264 → 4K | CC BY 4.0 (credit Vyacheslav Argenberg) | Lit wood fire |
| Fireplace | Crackling Fire.jpg | 4272×2848 → 4K | *check* | Home fireplace with sparks |
| Fireplace video | Fantastic-fireplace-fire-chimney-hearth-….webm | 1920×1080, 30 s | CC BY 3.0 on the page (described as CC0) | Real fire loop for the app |
| Christmas fireplace | 047 Stockings hung above fireplace – USACE-p15141coll5-9512.jpeg | 8140×5844 → 4K | *check:* US Army Corps of Engineers, normally public domain | Stockings on the mantel |
| Tree | Beaulieu Christmas Trees (Unsplash).jpg | 4000×3037 → 4K | CC0 (pre-2017 Unsplash) | Two lit firs |
| Tree | Trees with lights.jpg | 4242×2828 → 4K | CC0 | Lit trees |
| Tree | Christmas Tree.png | 3264×2448 → 1080p | CC0 | Artificial tree |
| Tree | White Christmas Tree Lights at Night.jpg | 3840×5120 portrait → 4K crop | CC0 | Outdoor plaza tree, white lights |
| Tree / mantel detail | Christmas ornaments on tree (Unsplash).jpg | 5760×3840 → 4K | CC0 (pre-2017 Unsplash) | Close-up ornaments |
| Menorah | Hanukkah candles and latkes.jpg | 3024×4032 portrait → 1080p crop | CC0 | All eight lit (can't show the night count); no high-res unlit menorah found |

The best high-resolution menorah will almost certainly be one you photograph yourself.

## CREDITS

None shipped yet.
