# Alexa and Google Assistant for Shantyman

Voice control through your own AWS account. The radio keeps one **outgoing** MQTT connection to
AWS IoT Core (TLS, port 8883, its own certificate), so it still accepts no connections. One Lambda
function answers Alexa and Google, sends commands to the radio and handles account linking.

```
Echo / Nest ─► Amazon / Google ─► Lambda (shantyman-voice) ─► AWS IoT Core ◄── radio (outgoing)
                                     reads the radio's state from its shadow
```

**Cost:** pennies a year. Lambda stays inside AWS's always-free allowance (1 million requests a
month). IoT Core is about $0.04 a year for the connection plus $1 per million messages. When you
create the AWS account, pick the **Paid** plan (the Free plan closes after 6 months) and add a
$1 budget alert (Billing → Budgets).

## What you can say

The radio's name is set in the app (Setup → Alexa & Google, default **Shantyman**); the lights and
scenes follow it ("Shantyman dial lights", "Shantyman drawer light", "Shantyman Night"). Adding or renaming
a lighting scene works the same way: discover / sync again. After renaming, say "Alexa, discover devices" and "Hey Google,
sync my devices".

| | Alexa | Google |
|---|---|---|
| Power | "turn on / off Shantyman" | same |
| Volume | "set Shantyman volume to 30", "turn up Shantyman", "mute Shantyman" | same |
| Source | "change the input to FM / AM / Shortwave / Phono / Bluetooth / USB / Music library / Internet radio on Shantyman" | "switch Shantyman to Bluetooth" |
| Stations | "change the channel to 101.5 on Shantyman", "…to WXRT", "…to channel 3" (favorite #3) | "play KEXP on Shantyman", "channel 98.7 on Shantyman" |
| Next / previous | "next on Shantyman" (stations on the radio bands and internet radio, tracks on Bluetooth / USB / library) | same |
| Pause / resume | "pause Shantyman" (mutes live radio and records) | same |
| Sound profile | "set Shantyman sound profile to Late night" | same |
| Bass / treble / sub | "set Shantyman bass to 4", "turn up Shantyman treble", "turn off Shantyman subwoofer" | "turn off Shantyman subwoofer" |
| Sleep timer | "set Shantyman sleep timer to 30" | "set a 30-minute timer on Shantyman" |
| Dial lights ("Shantyman dial lights") | "turn off Shantyman dial lights", "set Shantyman dial lights to 50 percent", "make Shantyman dial lights blue", "set them to warm white", "set Shantyman dial lights effect to flicker" | same ("…effect to twinkle") |
| Drawer light ("Shantyman drawer light") | "turn off Shantyman drawer light", "set it to 40 percent", "make it warm white" | same |
| Back-wall glow ("Shantyman back light", once its LED count is set) | "turn on Shantyman back light", "set Shantyman back light to 30 percent", "make Shantyman back light purple" | same |
| Floor glow ("Shantyman floor light", once its LED count is set) | "turn on Shantyman floor light", "set it to 20 percent", "make it warm white" | same |
| Lighting scenes (one scene device each, e.g. "Shantyman Night") | "turn on Shantyman Night", "set Shantyman dial lights scene to Fireside" | "activate Shantyman Party" |

Stations by name come from your favorites and the named stations in the station list, plus the
Internet tab. Settings, accounts, the network, firmware and guests can't be changed by voice.

## Setting it up (about 20 minutes, once)

> **AWS's newer "project" accounts** are fixed to one region (e.g. US East (Ohio)) and Alexa needs
> the function in US East (N. Virginia) for US English. Activate advanced features (free; it
> removes the project spend limit, so add a budget alert), add `"lambda:*"` to the
> `UsEast1Partitional` exception list in the account's region policy
> (`AdvancedModeRegionRestrictionSecurityControlPolicy`), then deploy with
> `AWS_REGION=us-east-2 LAMBDA_REGION=us-east-1 ./cloud/deploy.sh`: the radio's connection and
> the codes table stay in Ohio, only the function goes to N. Virginia.

1. **AWS** — make an account (Paid plan), install the AWS CLI and run `aws configure`.
2. **Deploy** — from the repo: `./cloud/deploy.sh`. It makes the radio's identity in IoT Core,
   the Lambda function and the secrets, and writes everything to paste into `cloud/out/SETUP.txt`
   (private: keep `cloud/out/` safe; it's ignored by git).
3. **Radio** — Setup → Alexa & Google → Connection: paste the endpoint, thing name, certificate
   and key, then *Save and connect*. The status turns ✓.
4. **Alexa** — at developer.amazon.com → Alexa → *Create skill*: name "Shantyman", *Smart Home*,
   your own model.
   - *Smart Home service endpoint*: the Lambda ARN from SETUP.txt.
   - *Account linking*: Auth Code Grant, with the URIs, client ID and secret from SETUP.txt,
     HTTP Basic, scope `radio`.
   - Copy the skill ID and run `ALEXA_SKILL_ID=<id> ./cloud/deploy.sh`.
   - On the radio: Settings → Smart home → Alexa & Google → **Get a link code** (admins only; good
     for 10 minutes, once).
   - In the Alexa app: More → Skills & Games → Your Skills → **Dev** → Shantyman → *Enable to use*,
     enter the link password from SETUP.txt **and** the link code, then "Alexa, discover devices".
   The skill stays in development: only your Amazon account (and anyone you add as a beta
   tester) can use it. No certification needed.
5. **Google** — at console.home.google.com: create a project → *Cloud-to-cloud* → add an
   integration, device type *Speaker*, with the fulfillment URL, OAuth client ID / secret and the
   authorization / token URLs from SETUP.txt. Then in the Google Home app: + → *Works with
   Google* → find your integration ("[test] …") → link with the link password and a fresh link code.
   Test integrations work on your own Google account.

## Changing things later

- **Rename the radio:** in the app; then "discover devices" / "sync my devices".
- **New code:** re-run `./cloud/deploy.sh` (keeps the certificate and secrets).
- **Disconnect one assistant:** Settings → Smart home → Alexa & Google → *Disconnect* next to
  Alexa or Google. The radio raises that assistant's link number in its shadow and the function
  refuses every token made under the old one; link again in the Alexa or Google Home app to
  reconnect. The same list shows when each was linked and last used.
- **Sign both assistants out:** raise `TOKEN_GEN` in `cloud/out/secrets.env` and re-run; link again.
- **Linking codes work once.** The deploy script makes a small DynamoDB table
  (`shantyman-voice-codes`, on-demand, rows delete themselves) that remembers used codes; a code
  presented a second time is refused.
- **Linking needs a link code from the radio, not just the password.** The radio puts only the
  code's SHA-256 in its shadow; the link page checks it there. A code works once, five tries
  (right or wrong) use it up, and it expires after 10 minutes. So a leaked password or a forwarded
  link page can't connect anyone who isn't signed in to the radio as an admin.
- **Publishing the skill** (so family members can use it without the 90-day beta): a published
  skill needs a name of its own (Shantyman by default), and Amazon's reviewers need a device to
  test. Run `REVIEW=1 ./cloud/deploy.sh` (add `BRAND="…"` to use another name): BRAND names the link page and
  the devices' maker; REVIEW=1 adds a review password (in SETUP.txt) that links only a pretend
  demo radio (`lambda/demo.mjs`, no link code needed), never yours. Put it in the skill's
  Testing Instructions. After approval, `REVIEW=0 ./cloud/deploy.sh` ends every demo link.
- **Keeping Node.js current:** the function runs on Lambda's `nodejs24.x`, and AWS applies
  security patches to it automatically (runtime updates: Auto). When a newer major version leaves
  preview, change `NODE_RUNTIME` in `deploy.sh` and re-run; CI tests the function on the same
  version. Node.js 24 is supported until Apr 30, 2028.
- **Replace the radio's certificate:** delete `cloud/out/radio-*.pem`, re-run, paste the new pair.
  (Deactivate the old one in IoT Core → Security → Certificates.)

## Tests

`cd cloud/lambda && npm test` — runs in CI with the firmware build.
