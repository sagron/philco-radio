#!/bin/sh
# One-time: make the key pair that release files are signed with.
#   - The private key goes to the GitHub secret SHANTYMAN_SIGNING_KEY (the release build signs with
#     it) and is kept in shantyman-signing-key.pem here: store that file somewhere safe and offline.
#   - The public key is written into include/release_key.h; commit that file.
# From the next release on, the radio refuses release files that aren't signed with this key.
# Needs openssl and the GitHub CLI (gh), signed in with access to this repo.
set -e
cd "$(dirname "$0")/.."
[ -e shantyman-signing-key.pem ] && { echo "shantyman-signing-key.pem already exists — not overwriting."; exit 1; }
openssl ecparam -name prime256v1 -genkey -noout -out shantyman-signing-key.pem
chmod 600 shantyman-signing-key.pem
PUB=$(openssl ec -in shantyman-signing-key.pem -pubout 2>/dev/null)
gh secret set SHANTYMAN_SIGNING_KEY < shantyman-signing-key.pem
{
  echo '#pragma once'
  echo '// Public key that release files must be signed with (ECDSA P-256), made by'
  echo '// tools/make_signing_key.sh. The private key is the GitHub secret SHANTYMAN_SIGNING_KEY.'
  echo 'static const char RELEASE_PUBKEY_PEM[] ='
  printf '%s\n' "$PUB" | sed 's/.*/    "&\\n"/'
  echo '    ;'
} > include/release_key.h
echo "Done. Commit include/release_key.h; keep shantyman-signing-key.pem safe (and out of git)."
