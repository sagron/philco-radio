# Publishing the Alexa skill and the Google integration

What each store asks for, ready to paste, and what's left for you to do in the consoles.
Checked against Amazon's and Google's guides on December 3, 2026.

## First: do you need to publish?

| | Without publishing | Published |
|---|---|---|
| **Alexa** | Works indefinitely for the Amazon account that owns the skill. Others need a beta invite: up to 500 testers, and a beta test ends after 90 days (start a new one to continue). | Anyone can find **Shantyman** in the Alexa app. |
| **Google** | Works for Google accounts added to the integration's Google Cloud project. | Anyone can find it under *Works with Google*. |

For one household, neither is needed: link with the owner's Amazon account, and add family
members' Google accounts to the project. Publish when radios go to other homes.

**Google certifies hardware that's on sale.** Its submission asks for product links: pages showing
the device is commercially available under your brand, one per product. A home-built radio can't
pass that, so Google stays in test mode until Shantyman radios are sold. Alexa has no such rule.

## Pages the stores need (live after the next `publish.sh`)

| | URL |
|---|---|
| Privacy policy | `https://shantyman.app/privacy` |
| Terms of use | `https://shantyman.app/terms` |
| Customer guide (getting started, what to say, troubleshooting) | `https://shantyman.app/voice` |

All three are plain pages that work on phones and desktops, as Amazon requires (no PDFs). The
terms are a plain-language draft: have them read by someone qualified before launching to the public.

## Alexa: store listing (Distribution → Skill preview, English (US))

**Skill name:** Shantyman

**One-sentence description:**
Control your Shantyman radio, its lights and moods with Alexa.

**Detailed description:**

> Shantyman lets Alexa control your Shantyman radio: turn it on and off, set the volume, change the
> input and station, skip and pause, and set its dial lights, drawer light and moods.
>
> To get started:
> 1. In the Shantyman app, open Settings, then Alexa & Google, and tap Set up voice control.
> 2. Choose your profile and tap Get a code.
> 3. Enable this skill and type the code when asked.
> 4. Say "Alexa, discover devices."
>
> Then try:
> "Alexa, turn on Shantyman."
> "Alexa, set the volume of Shantyman to five."
> "Alexa, change the input to FM on Shantyman."
>
> If you renamed your radio in the Shantyman app, use that name instead. Supported: power, volume
> and mute, inputs (AM, FM, shortwave, Bluetooth, USB, internet radio, phono and TV when fitted),
> stations and favorites, next, previous, pause and resume, bass and treble, lights (on and off,
> brightness, color and white temperature), lighting scenes and moods. Help:
> https://shantyman.app/voice

**Example phrases** (they must match the description, and the first must start with "Alexa,"):
1. Alexa, turn on Shantyman.
2. Alexa, set the volume of Shantyman to five.
3. Alexa, change the input to FM on Shantyman.

**Keywords:** radio, vintage radio, internet radio, FM, turntable, smart lights, Shantyman

**Icons:** `docs/brand/alexa-108.png` (small) and `docs/brand/alexa-512.png` (large). Navy
versions are beside them if the transparent ones look thin on Amazon's white store page.

**Category:** Smart Home (set automatically for a Smart Home skill).

**Privacy Policy URL / Terms of Use URL:** as in the table above.

## Alexa: privacy and compliance (Distribution → Privacy & Compliance)

| Question | Answer | Why |
|---|---|---|
| Does this skill allow users to make purchases or spend real money? | No | |
| Does this skill collect users' personal information? | No | No names, emails, addresses or recordings; see the privacy notice. |
| Is this skill directed to or does it target children under the age of 13? | No | |
| Does this skill contain advertising? | No | |
| Export compliance | Tick | |
| Testing instructions | See below | |

## Alexa: testing instructions (paste, then put in the code)

Run `REVIEW=1 ./cloud/deploy.sh` first: it adds a review code (in `cloud/out/SETUP.txt`) that
links only a pretend demo radio, never a real one.

> Account linking uses a one-time code instead of a username and password, the way a TV links
> to an app. For review, use this code, which works any number of times and links a demo radio:
>
> **Code: XXXXXXXX**
>
> 1. Enable the skill. The linking page asks for a code: type the one above and press Link.
> 2. Say "Alexa, discover devices." You'll find "Shantyman" (a speaker), its lights
>    ("Shantyman dial lights", "Shantyman drawer light", "Shantyman back light", "Shantyman top lamp",
>    "Shantyman disco ball") and its scenes and moods
>    ("Shantyman Night", "Shantyman Dinner" and others).
> 3. Everything works by voice and in the Alexa app: power, volume, mute, input, channel, next,
>    previous, pause, play, equalizer, lights and scenes. The demo radio is always online and
>    remembers what you set, so a change shows when you ask again. It makes no sound.
>
> No two-step verification is involved. English (US) only. Proactive state reports are on
> (Send Alexa Events).

On a resubmission, add a short change log at the top of the instructions, and check the code
still links before submitting (Amazon asks for test credentials to be rechecked every time).

## Alexa: before you press Submit

1. `bash cloud/publish.sh`, so `/terms` and `/voice` are live; open both on a phone.
2. `REVIEW=1 ./cloud/deploy.sh`, then link the code from your own Alexa app, discover, and try
   each example phrase on the demo radio. Unlink afterwards.
3. Permissions → **Send Alexa Events** on (see Live updates in `cloud/README.md`).
4. Certification → Validation: run it and fix anything it flags.
5. Submit. After approval, publish when you're ready. Leave the review code in place while the
   skill is in certification. `REVIEW=0 ./cloud/deploy.sh` ends every demo link, so only run it
   once you're sure no further review is coming; run `REVIEW=1` again before any resubmission.

## Google: what certification needs (when there's a product on sale)

Do these in the Google Home Developer Console, under the integration:

1. **Test Suite:** run it from Test in the console, with *Test Request Sync* on, and get 100%.
   The demo radio via the review code makes a good test account. Keep it linked until approval,
   since Google may run remote tests.
2. **Company profile:** fill in and confirm The Software Nexus's details.
3. **Policy review:** confirm compliance with Google's developer policies.
4. **Verification info:**
   - Test account: say that linking uses a code, and give the review code (no username,
     password or second factor).
   - A screenshot of the linking page (`https://api.shantyman.app/auth`, the code box).
   - Product links: the page where Shantyman radios are sold. *This is the blocker today.*
   - Notification video: not needed; the integration sends no notifications.
5. **Documentation:** the Test Suite result ID, and tick that no safety-related device type
   (cooktop, oven, etc.) is included.
6. Make sure the console's fulfillment, authorization and token URLs use
   `https://api.shantyman.app/...`; the next `cf-setup.sh` run then turns `REQUIRE_EDGE` on by itself
   (see `cloud/README.md`).

Until then, add household members' Google accounts to the Google Cloud project (IAM, Viewer) so
they can link in test mode.
