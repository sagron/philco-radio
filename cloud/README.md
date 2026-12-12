# Alexa and Google Assistant for Shantyman

One shared voice service that many radios use, each completely separate. A radio sets itself up
from its own settings: it makes its own key and gets its own AWS IoT identity, then keeps one
**outgoing** MQTT connection (TLS, port 8883), so it still accepts no connections. People link
Alexa or Google TV-style, with a code the radio shows them for one of their profiles.

```
Echo / Nest ─► Amazon / Google ─► Lambda (shantyman-voice) ─► AWS IoT Core ◄── radios (outgoing)
                                     links → radios + profiles; reads each radio's shadow
```

How a request finds the right radio and profile: every token names one **link**; a link names the
radios it may reach and, for each, the profile it was made for. Device ids carry their radio
(`<radio>:<device>`), and a request for a radio outside its link is refused before anything is
read or sent. Each radio's certificate can only use its own topics (one IoT policy with the
thing-name variable). See the design doc for who-spoke handling and per-profile favorites.

**Cost:** pennies a year. Lambda stays inside AWS's always-free allowance (1 million requests a
month). IoT Core is about $0.04 a year for the connection plus $1 per million messages. When you
create the AWS account, pick the **Paid** plan (the Free plan closes after 6 months) and add a
$1 budget alert (Billing → Budgets).

## What you can say

The radio's name is set in the app (Setup → Alexa & Google, default **Shantyman**). The radio itself
is just the name ("Shantyman"; "Shantyman radio" also finds it), and the lights and
scenes follow the name ("Shantyman dial lights", "Shantyman drawer light", "Shantyman Night"). Say the full
name for volume: a bare "radio volume up" goes to the Echo or phone you're talking to.
Alexa is told the lights are parts of the radio: the app still lists them separately, but adding or
moving the radio to a group takes its lights along. Google Home has no parts, only rooms (one per device): set **Room** in the same place and new
devices land there; ones already in Google Home are moved in its app.
Alexa drops any device whose names include one of its reserved words ("music", "bass", "treble", "volume",
"timer" and a few more), so a sound profile or scene called that is renamed for Alexa ("Music profile"). Adding or renaming
a lighting scene works the same way: discover / sync again. After renaming, say "Alexa, discover devices" and "Hey Google,
sync my devices".

Google gets the radio's name alone, with no "radio" name or nickname: Gemini takes "turn on the
radio" as a request to play a station. Names with "Shantyman" also go as "Shanty man"
nicknames, since speech recognition often writes it as two words, and a name that matches no
device sends Gemini to shanty music instead (`M.heard`).

| | Alexa | Google |
|---|---|---|
| Power | "turn on / off Shantyman" | same |
| Volume | "set Shantyman volume to 3" (Alexa: 0–10), "turn up Shantyman", "mute Shantyman" | same |
| Source | "change the input to FM / AM / Shortwave / Phono / Bluetooth / USB / Music library / Internet radio on Shantyman" | "switch Shantyman to Bluetooth" |
| Stations | "change the channel to 101.5 on Shantyman", "…to WXRT", "…to channel 3" (favorite #3) | "play KEXP on Shantyman", "channel 98.7 on Shantyman" |
| Next / previous | "next on Shantyman" (stations on the radio bands and internet radio, tracks on Bluetooth / USB / library) | same |
| Pause / resume | "pause Shantyman" (mutes live radio and records) | same |
| Sound profile | "set Shantyman sound profile to Late night" | same |
| Bass / treble / sub | "turn up the bass on Shantyman", "set the treble on Shantyman to 4" (Alexa's equalizer), "turn off Shantyman subwoofer" | "turn off Shantyman subwoofer" |
| Sleep timer | "set Shantyman sleep timer to 30" | "set a 30-minute timer on Shantyman" |
| Dial lights ("Shantyman dial lights") | "turn off Shantyman dial lights", "set Shantyman dial lights to 50 percent", "make Shantyman dial lights blue", "set them to warm white", "set Shantyman dial lights effect to flicker" | same ("…effect to twinkle") |
| Drawer light ("Shantyman drawer light") | "turn off Shantyman drawer light", "set it to 40 percent", "make it warm white" | same |
| Back-wall glow ("Shantyman back light", once its LED count is set) | "turn on Shantyman back light", "set Shantyman back light to 30 percent", "make Shantyman back light purple" | same |
| Floor glow ("Shantyman floor light", once its LED count is set) | "turn on Shantyman floor light", "set it to 20 percent", "make it warm white" | same |
| Any other light zone, by the name you gave it ("Shelf" → "Shantyman shelf light"; "Desk lamp" stays "Shantyman desk lamp"), once it's fitted. Two zones with one name get numbers | "turn off Shantyman shelf light", "set Shantyman desk lamp to 40 percent", "make Shantyman shelf light blue" | same |
| Lighting scenes (one scene device each, e.g. "Shantyman Night") | "turn on Shantyman Night", "set Shantyman mood to Fireside", "set Shantyman to night mode" | "activate Shantyman Party", "set Shantyman to night mode" (the radio's mood setting) |

Stations by name come from your favorites and the named stations in the station list, plus the
Internet tab. Settings, accounts, the network, firmware and guests can't be changed by voice.

## Setting it up (about 20 minutes, once)

> **AWS's newer "project" accounts** are fixed to one region (e.g. US East (Ohio)) and Alexa needs
> the function in US East (N. Virginia) for US English. Activate advanced features (free; it
> removes the project spend limit, so add a budget alert), then in the organization's region policy
> (`AdvancedModeRegionRestrictionSecurityControlPolicy`) let this account use what the service needs in
> N. Virginia: add `"dynamodb:*"`, `"iot:*"`, `"secretsmanager:*"` and `"ssm:*"` to the
> `UsEast1Partitional` exception list (`"lambda:*"`, `"logs:*"`, `"kms:*"` and `"iam:*"` are already
> there) plus a statement denying those four in us-east-1 to every other account
> (`StringNotEquals aws:PrincipalAccount <this account>`). Then everything runs in us-east-1 with plain
> `./cloud/deploy.sh`, so voice depends on one region, not two. (Without that change:
> `AWS_REGION=us-east-2 LAMBDA_REGION=us-east-1 ./cloud/deploy.sh` keeps the radios' connection and
> the codes table in Ohio and puts only the function in N. Virginia.)

**Updating later, from AWS CloudShell** (no uploads): clone this repo once, then pull and run
the script you need.

```
git clone https://github.com/sagron/shantyman-radio.git ~/shantyman     # once
cd ~/shantyman && git pull
bash cloud/publish.sh          # both of the next two, in one go
bash cloud/update-voice.sh     # new voice-service code only (keeps every setting, secret and link)
bash cloud/cf-setup.sh         # homepage, privacy page, room, Find my radio (temporary Cloudflare token)
bash cloud/push-setup.sh       # live-update credentials (Enter skips any prompt)
```

Don't re-run `deploy.sh` from a fresh clone: its secrets live in `cloud/out/` on the machine that
first ran it, and without them it makes new ones, which signs every Alexa and Google link out.

1. **AWS** — make an account (Paid plan), install the AWS CLI and run `aws configure`.
2. **Deploy** — from the repo: `./cloud/deploy.sh`. It makes the radios' shared IoT policy, the
   table, the Lambda function and the secrets, and writes the Alexa and Google settings to
   `cloud/out/SETUP.txt` (private: keep `cloud/out/` safe; it's ignored by git). With shantyman.app in
   front (below), run it as `PUBLIC_URL=https://api.shantyman.app ./cloud/deploy.sh` so the addresses
   it prints for Alexa and Google use that name. Privacy policy URL for both consoles:
   `https://shantyman.app/privacy`; terms of use `https://shantyman.app/terms`; customer guide
   `https://shantyman.app/voice`. Put the voice
   service address it prints in `include/config.h` (`VOICE_SERVICE_URL`) if it isn't already.
3. **Alexa** — at developer.amazon.com → Alexa → *Create skill*: name "Shantyman", *Smart Home*,
   your own model.
   - *Smart Home service endpoint*: the Lambda ARN from SETUP.txt.
   - *Account linking*: Auth Code Grant, with the URIs, client ID and secret from SETUP.txt,
     HTTP Basic, scope `radio`.
   - Copy the skill ID and run `ALEXA_SKILL_ID=<id> ./cloud/deploy.sh`.
4. **Google** — at console.home.google.com: create a project → *Cloud-to-cloud* → add an
   integration, device type *Speaker*, with the fulfillment URL, OAuth client ID / secret and the
   authorization / token URLs from SETUP.txt.

That's all the one-time work. For each radio, after flashing:

1. **Set up** — an admin opens Settings → Alexa & Google → **Set up voice control**. A few
   seconds later the status turns ✓.
2. **Get a code** — anyone signed in picks one of their profiles and taps **Get a code**
   (profiles with a PIN ask for it). The code lasts 10 minutes and works once.
3. **Link** — in the Alexa app: Skills → Shantyman → *Enable / Link*; in Google Home: + →
   *Works with Google* → Shantyman. Type the code; "Add another radio" takes more codes, so one
   Amazon or Google account can control several radios. Then "Alexa, discover devices".

Until the skill is published it works for your Amazon account and anyone you add as a beta tester
(Distribution → Beta test); the Google integration works for people added to its Google Cloud
project (Viewer). Publishing removes both limits.

## Live updates (optional)

Without this, Alexa and Google ask the radio for its state when they need it, so their apps can
show a knob turned on the radio a few minutes late, and Google needs "sync my devices" after you
add or rename a light. With it, the voice service tells them at once (`lambda/push.mjs`): Alexa
ChangeReports and device-list updates, Google Report State and Request Sync. An AWS IoT rule passes
each radio's shadow change to the function; the demo radio's changes are passed on after each
command.

1. **Alexa**: in the developer console, your skill → Permissions → turn on **Send Alexa Events**,
   and note the Alexa Skill Messaging client ID and secret it shows.
2. **Google**: in the Google Cloud console for the integration's project, enable the **HomeGraph
   API**, then IAM → Service accounts → Create (no roles needed) → Keys → Add key → JSON. Upload the
   file to CloudShell.
3. In CloudShell: `bash push-setup.sh`. It asks for each (Enter skips one), stores them in AWS's
   encrypted settings, deletes the key file, and turns the updates on. `bash push-setup.sh --remove`
   undoes all of it.

Alexa links made before step 1 need linking again (disable and enable the skill): the event token
arrives only at linking. Google links work straight away.

## Each radio's own name and certificate (no browser warning)

With a device domain on Cloudflare (ours is `shantyman.dev`), every set-up radio gets its own name,
`<radio id>.r.shantyman.dev`, pointing at its address on the home network, and a real Let's Encrypt
certificate for it, so browsers and phones stop warning. The radio makes its own key and runs Let's
Encrypt itself; the voice service only writes the two DNS records involved (the name's address and
Let's Encrypt's check record), only under that radio's own name, and only when the radio signs the
request with its secret. An admin's own domain set up under Settings → Certificate stays theirs.

1. In Cloudflare: **My Profile → API Tokens → Create token** with *Zone → DNS → Edit* and
   *Zone → Zone → Read*, for that one zone only.
2. In CloudShell (prompts for it; nothing is shown or kept in the history):
   `read -s -p "Cloudflare token: " T && aws ssm put-parameter --region us-east-1 --name /shantyman/cloudflare-token --type SecureString --value "$T" --overwrite; unset T; echo`
3. Deploy with `RADIO_DOMAIN=shantyman.dev ./cloud/deploy.sh` (the function reads the token from the
   settings store when it needs it).

Radios pick it up by themselves within the hour (or at their next restart). Routers with "DNS
rebinding protection" refuse internet names that lead to home addresses; the radio checks its name
works on its own network before the app uses it for guest QR codes, and keeps using the address
otherwise. If renewal ever fails the radio keeps working, with the warning back until it succeeds.

## shantyman.app on Cloudflare (homepage, find, api, scenes)

`cf-setup.sh`, run once in CloudShell with a temporary Cloudflare token, sets up the following. It's safe to run again.

**The setup token between runs:** after checking a pasted token, the script offers to save it in AWS
(`/shantyman-setup/cloudflare-token`, encrypted). Later runs, and `publish.sh`, use it without asking.
It's deliberately outside `/shantyman/`, which the voice service can read, because this token can
deploy the Worker and change DNS. `--ask-token` pastes a different one. A `CF_SETUP_TOKEN` environment variable, if set, is used first. `--forget-token` deletes the
saved copy; then delete the token in Cloudflare too. Giving it an end date in Cloudflare (TTL) is a
good backstop. If Cloudflare refuses the saved token (expired or deleted), the script stops and says
how to replace it.

**Kept in AWS, not in this repo:** the voice service's Lambda function URL, which the script reads
from AWS each run and gives the Worker as a secret (`ORIGIN_URL`), and the contact email on the privacy
notice, terms and voice help. The pages carry `{{CONTACT_EMAIL}}`. The first run asks for the address
and saves it in `/shantyman-setup/contact-email`; later runs fill it in from there, and
`--ask-contact` changes it.

- **One Worker** (`edge/worker.mjs`, free plan) on `shantyman.app` (homepage `edge/home.html`), `www` (redirects to the apex), `find` (Find my radio) and `api` (the voice service, unchanged paths). It forwards to the Lambda function URL (the `ORIGIN_URL` secret). It also passes the visitor's real address in `x-shantyman-client-ip`, together with `x-shantyman-edge: EDGE_SECRET`. The voice service only believes that address when the secret matches (`clientIp` in `index.mjs`), so nobody can pretend to be on someone else's home network.
- **R2 bucket `shantyman-scapes`** on `scapes.shantyman.app`, with CORS and an empty `index.json` (the scene library; `tools/scapes`).
- **Protective records:**
  - Both domains: null MX, SPF `-all` and DMARC reject, skipped on a domain that already has email.
  - `shantyman.app`: one CAA record (Let's Encrypt). Cloudflare automatically adds its own certificate authorities to match the zone's SSL/TLS settings.
  - `shantyman.dev`: CAA for Let's Encrypt only, with no wildcards.
- **Firewall rules** (free plan), in place of **Bot Fight Mode, which stays off**: it challenges
  Amazon's server-to-server call to `/token`, so Alexa account linking fails, and the free plan can't
  exempt one address. The token needs *Zone → Zone WAF → Edit* as well (Firewall Services isn't enough; if
  the dashboard doesn't offer Zone WAF, `cf-setup.sh --print-rules` prints the rules to add by hand), and optionally *Zone → Bot
  Management → Read* so the script warns if Bot Fight Mode gets turned back on. Rules are named
  "Shantyman: …"; any others you add on the zone are kept. Skip with `--skip-firewall`.
  - `api`: only the voice service's own addresses, each with its method (POST `/google`,
    `/register`, `/radio`, `/announce`, `/token`, `/auth`; GET `/find`, `/find/where`, `/auth`).
  - The homepage, `find` and `scapes`: read-only (GET, HEAD, OPTIONS).
  - Common break-in probes (`/wp-`, `.php`, `/.env`, `/.git`, `/cgi-bin`) blocked before the Worker.
  - Rate limit: `/auth`, `/find`, `/find/where`, `/where` at 30 requests per 10 seconds per address
    (never `/token`, `/google` or `/radio`, where Amazon, Google and radios share addresses).
  **Keep them in step when adding things:**
  - A new voice-service address (`index.mjs`) goes in the `api` rule too (`POSTS` or the GET list in
    `edge/setup.sh.in`), or it's blocked in production. `test/firewall.test.mjs` fails in CI until
    they match.
  - A new page on the homepage needs nothing if it only GETs. One that POSTs, or a new name on the
    zone (like `find` or `scapes`), needs the read-only rule changed.
  - Then rebuild with `python3 cloud/edge/bundle.py` and rerun `cf-setup.sh` (or `publish.sh`).

Edit the files in `edge/`, then rebuild the one-file script with `python3 cloud/edge/bundle.py`.

## Alerts and a budget (recommended)

`publish.sh` runs this as its last step (`--skip-alerts` leaves it out), or run `bash cloud/alerts-setup.sh` by itself. The first time it asks for an email and a monthly budget (default $10), then
sets up email alerts. AWS emails you once to confirm; click it or nothing arrives. Later runs reuse that
email and budget without asking; to change them, run it with `ALERT_EMAIL=… BUDGET=…`. `--remove`
undoes it.

- **Errors:** the voice service failing, 5 or more in 5 minutes.
- **Throttled:** AWS turning requests away.
- **Busy:** over 5,000 requests in an hour, a flood or something stuck in a loop.
- **Edge secret:** the Worker and the voice service disagreeing on their shared secret. Find my radio
  and linking stop until `cf-setup.sh` is rerun.
- **Budget** for the whole AWS account: an email at 80% spent, and when the month's forecast goes over.

Each alarm emails when it trips and again when it clears. To try one:
`aws cloudwatch set-alarm-state --region us-east-1 --alarm-name "shantyman-voice errors" --state-value ALARM --state-reason test`.

**Direct calls to the AWS address.** The voice service logs a `direct` line for any request that skips
`api.shantyman.app` (and so skips the Cloudflare firewall). `cf-setup.sh` (and so `publish.sh`) checks
the last 14 days: with no `direct` lines it sets `REQUIRE_EDGE=1` on the function so they're refused;
otherwise it lists them and leaves them allowed. The usual cause is the Google console still using the
function's own address for its fulfillment, authorization or token URL: change those to
`https://api.shantyman.app/...` and run it again. `cf-setup.sh --allow-direct` allows them again.

By hand, to check the last week:

```bash
aws logs filter-log-events --region us-east-1 --log-group-name /aws/lambda/shantyman-voice \
  --start-time $(( ($(date +%s) - 7*86400) * 1000 )) --filter-pattern direct --query 'events[].message' --output text | head
```

To turn it on (keeps the other settings; change `'1'` to `None` and `e[...]=` to `e.pop(...)` to undo):

```bash
aws lambda get-function-configuration --region us-east-1 --function-name shantyman-voice --query Environment.Variables > /tmp/env.json
python3 -c "import json;e=json.load(open('/tmp/env.json'));e['REQUIRE_EDGE']='1';print(json.dumps({'Variables':e}))" > /tmp/env2.json
aws lambda update-function-configuration --region us-east-1 --function-name shantyman-voice --environment file:///tmp/env2.json --query LastUpdateStatus
```

`deploy.sh`, `cf-setup.sh` and `push-setup.sh` merge their settings into the function's existing
ones, so a later deploy keeps `REQUIRE_EDGE` (deploy.sh needs `jq` for that, which CloudShell has).

## Changing things later

- **Rename the radio:** in the app; then "discover devices" / "sync my devices".
- **New code for the function:** re-run `./cloud/deploy.sh` (keeps the secrets).
- **Disconnect a link:** Settings → Alexa & Google lists the links: members see their own,
  admins everyone's. *Disconnect* ends that link on this radio at once (a link that reached
  several radios keeps the others); link again with a new code.
- **Sign everyone out:** raise `TOKEN_GEN` in `cloud/out/secrets.env` and re-run; link again.
- **A radio that's sold or reset:** Settings → Alexa & Google → Advanced → *Forget this radio's
  setup* ends every link to it. Factory-resetting does the same on the radio's side.
- **Codes:** 8 characters, 10 minutes, once each; a code that two people type at the same moment
  works for only one of them. The link page allows 20 tries an hour from one address, and a radio
  20 codes an hour; an address can set up 5 radios an hour, and the service 200 a day.
- **Publishing the skill** (so others can use it without the beta; listing text, reviewer
  instructions and both stores' checklists are in [docs/PUBLISHING.md](../docs/PUBLISHING.md)): Amazon's reviewers need a
  device to test. Run `REVIEW=1 ./cloud/deploy.sh` (add `BRAND="…"` for another name): it adds a
  review code (in SETUP.txt) that links only a pretend demo radio (`lambda/demo.mjs`), never a
  real one. Put it in the skill's Testing Instructions. After approval, `REVIEW=0 ./cloud/deploy.sh`
  ends every demo link.
- **Keeping Node.js current:** the function runs on Lambda's `nodejs24.x`, and AWS applies
  security patches to it automatically (runtime updates: Auto). When a newer major version leaves
  preview, change `NODE_RUNTIME` in `deploy.sh` and re-run; CI tests the function on the same
  version. Node.js 24 is supported until Apr 30, 2028.
- **Replace a radio's certificate:** forget its setup and set it up again (it becomes a new radio;
  deactivate the old certificate in IoT Core → Security → Certificates).

## Tests

`cd cloud/lambda && npm test` — runs in CI with the firmware build.

## Names: shantyman.app is ours, shantyman.dev is the radios'

The radios' names sit under `r.` on the device domain. The voice service refuses to create or delete any DNS record outside that part: `cloudflare.mjs` has the guard, and there are tests for it. This matters because the Cloudflare token can edit the whole zone, and a token can't be limited to some of a zone's names.

Radios live on a separate domain used only for devices, **shantyman.dev** ("dev" for device), so they're a different site from ours in every browser, old ones included. The voice service's Cloudflare token can only reach `shantyman.dev`, and the guard below is a second layer.

| Name | Used for |
|---|---|
| `shantyman.app`, `www` | the website |
| `scapes` | scene library (Cloudflare R2 custom domain; `tools/scapes`) |
| `find` | Find my radio (CloudFront in front of the voice service) |
| `api` | voice service / Alexa and Google endpoints, if given a custom domain |
| `docs`, `help`, `status`, `mail`, MX/SPF/DKIM records | kept for later |
| `<radio id>.r.shantyman.dev` | **radios only**: `A` = home address, `_acme-challenge` TXT while certifying. Managed by the voice service; never edit by hand |

`RADIO_SUBDOMAIN` changes `r` if ever needed. Radio ids are 12 random characters (`a-z` and `2-9`), so they can't collide with each other in practice, and being under `r.` they can't collide with our own names at all.

**Isolation that doesn't depend on browser updates.** A radio's session cookie is host-only and named `__Host-psess`. The `__Host-` prefix means browsers only accept it from that exact name, so neither another radio nor anything else under the domain can set or overwrite it. Browsers that predate the prefix still keep it host-only. Any cookie our own services ever set should use the same pattern.

The complete fix, which also works on old devices, is a domain used only for devices (`RADIO_DOMAIN`). Every browser ever made already treats two different `.app` / `.net` domains as separate sites, so that needs no list update. Listing `r.<device domain>` on the Public Suffix List is then optional. Let's Encrypt reads the list on its own servers, so its per-domain cap is lifted immediately for every device. Only the extra radio-to-radio separation in browsers would wait on updates.

Let's Encrypt limits how many new certificates one registered domain gets per week (currently 50; renewals don't count). That doesn't matter for a household, but it would for a product run at scale. Later, the radios can move to a separate domain used only for devices, as Plex does with `plex.direct`. That also keeps a device's pages from sharing cookies with the website. `RADIO_DOMAIN` is the only thing that would change.
