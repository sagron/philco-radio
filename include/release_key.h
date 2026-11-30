#pragma once
// Public key that release files must be signed with (ECDSA P-256, PEM). While it is empty,
// releases install with only the HTTPS check against GitHub. Make a key pair once with
// tools/make_signing_key.sh: it prints the public key to paste here and stores the private key
// as the GitHub secret SHANTYMAN_SIGNING_KEY, which the release build uses to sign
// firmware.bin.sig / littlefs.bin.sig. From then on an unsigned or wrongly signed release is
// refused.
static const char RELEASE_PUBKEY_PEM[] = "";
