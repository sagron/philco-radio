# Scapes: scene packs for the display

Scenic video for the now-playing display: coastlines, mountains, water, forest, desert, Earth from space, and real fireplaces. Each scene is a seamless loop, cross-faded on track changes and lit by the music.

The packs are hosted on a website. Each display tablet downloads the ones it wants into browser storage, so they play offline and never use the radio's flash.

## On your computer

You need **Python 3.9+** and **ffmpeg**:

- macOS: `brew install ffmpeg`
- Windows: `winget install ffmpeg`
- Linux: `sudo apt install ffmpeg`

Allow about **15 GB free** for the raw downloads. The space-station footage alone is several big 4K files.

```
git clone <this repo> && cd shantyman-radio
python3 tools/scapes/scapes.py fetch     # downloads everything in sources.json (resumes if interrupted)
python3 tools/scapes/scapes.py build     # finds steady shots, makes 1080p + 4K loops, writes index.json
```

- `fetch` puts the raw files in `scapes-work/raw/<source>/` and the photos for the still scenes in `scapes-work/photos/`. If a page can't be read automatically, it tells you which page to open and which folder to save the video into. Then run `build`.
- `build` writes the finished site to `scapes-work/site/scapes/`. It takes a while: each scene is encoded once for 1080p and once for 4K.
- To check a source by eye: `python3 tools/scapes/scapes.py contact <source id>` makes a contact sheet with timestamps. If the automatic shot picker chose badly, put `"segments": [[start, seconds], …]` on that source in `sources.json`.
- `--only coast` limits any step to one pack or source. `--no-4k` skips the 4K versions.

## Publishing

**Amazon S3 + CloudFront.** The bucket comes from `cloud/scapes-deploy.sh`, run in AWS CloudShell. Then upload from the computer:

```
python3 tools/scapes/scapes.py upload --to s3://shantyman-scapes-<account>/scapes
```

**Cloudflare R2 (recommended: free tier of 10 GB stored, and downloads are never charged).** One-time setup in the Cloudflare dashboard:

1. **R2 › Create bucket**, named `shantyman-scapes`.
2. In the bucket, go to **Settings › Custom Domains** and connect `scapes.shantyman.app` (the name reserved for it; see `cloud/README.md`). Leave the `r2.dev` address off: it's rate-limited and meant for testing.
3. In the bucket, go to **Settings › CORS policy** and paste `cloud/r2-cors.json`.
4. Go to **R2 › Manage API tokens › Create**, give it **Object Read & Write** on that bucket only, then on your computer run `aws configure --profile r2`. Paste the Access Key ID and Secret there, never into a chat, and use region `auto`.

Then upload:

```
python3 tools/scapes/scapes.py upload --to s3://shantyman-scapes --endpoint https://<account id>.r2.cloudflarestorage.com --profile r2
```

Give the bucket a public custom domain with a CORS rule allowing GET from any origin.

**Anywhere else.** `python3 tools/scapes/scapes.py zip` makes one zip of the site, which you can put on any static host that sends `Access-Control-Allow-Origin: *`.

Then, on each display, open **Settings › Scenes**:

1. **Scene library** is `https://scapes.shantyman.app/` by default (change it only for another host).
2. Tap **Download** on the packs you want.
3. In the radio app, pick **Scenes: …** as a mood's visualizer.

The photo backgrounds for the fireplace, tree and menorah can live in the same site, under `plates/` (see `docs/photo-plates.md`).

## Sources and licences

`sources.json` lists only public-domain, CC0 or CC BY footage. The National Park Service clips must not suggest that the NPS endorses the radio. NASA footage must not show NASA's logos. Credits appear briefly on screen with each scene and are listed in `site/scapes/CREDITS.txt`. The script refuses any other licence. Anything marked "check" should be confirmed on its page before publishing.
