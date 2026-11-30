# PlatformIO upload over HTTPS for the ESP32-P4 (env shantyman-ota): the radio opens no port but 443,
# so laptop uploads go to https://<upload_port>/api/update instead of ArduinoOTA.
#
#   export SHANTYMAN_UPDATE_TOKEN=...      # app: Setup → Firmware → Laptop upload token
#   pio run -e shantyman-ota -t upload     # firmware
#   pio run -e shantyman-ota -t uploadfs   # web files (your stations, accounts and certificates stay)
#
# With the radio's own (self-signed) certificate, tell curl to trust it, e.g.
#   export SHANTYMAN_CURL_OPTS="--cacert radio.pem"   (the certificate saved from the browser)
# A Let's Encrypt certificate (Setup → People → HTTPS certificate) needs nothing extra.
import hashlib
import os
import shlex
import subprocess

Import("env")  # noqa: F821  (provided by PlatformIO)


def upload(source, target, env):
    image = str(source[0])
    part = "fs" if any(k in os.path.basename(image).lower() for k in ("littlefs", "spiffs", "fs")) else "fw"
    host = env.subst("$UPLOAD_PORT") or "music.local"
    token = os.environ.get("SHANTYMAN_UPDATE_TOKEN", "")
    if not token:
        print("Set SHANTYMAN_UPDATE_TOKEN first (in the app: Setup → Firmware → Laptop upload token).")
        return 1
    with open(image, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    cmd = ["curl", "--fail-with-body", "-sS", "--max-time", "300"]
    cmd += shlex.split(os.environ.get("SHANTYMAN_CURL_OPTS", ""))
    cmd += ["-X", "POST", "-H", "Authorization: Bearer " + token, "-H", "Content-Type: application/octet-stream",
            "-H", "X-Image-SHA256: " + digest,
            "--data-binary", "@" + image, "https://%s/api/update?part=%s" % (host, part)]
    print("Uploading %s (%s, SHA-256 %s) to https://%s ..." % (os.path.basename(image),
          "web files" if part == "fs" else "firmware", digest[:16], host))
    rc = subprocess.call(cmd)
    print("" if rc == 0 else "Upload failed (curl exit %d)." % rc)
    return rc


env.Replace(UPLOADCMD=upload)  # noqa: F821
