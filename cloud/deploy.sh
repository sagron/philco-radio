#!/usr/bin/env bash
# Shantyman voice control: sets up (or updates) the shared voice service on AWS in one go.
# Radios then set themselves up from their own settings (Alexa & Google → Set up voice control),
# and people link Alexa or Google with the code a radio shows. Nothing per radio happens here.
#
#   ./cloud/deploy.sh                       first run: the radios' IoT policy, the codes table,
#                                           the Lambda function and its secrets
#   ALEXA_SKILL_ID=amzn1.ask.skill.… ./cloud/deploy.sh
#                                           after creating the Alexa skill: lets it call Lambda
#   REVIEW=1 ./cloud/deploy.sh              adds a code for certification reviewers (demo radio);
#                                           REVIEW=0 removes it
#
# Needs the AWS CLI v2 (signed in: `aws configure`), zip and openssl. Region: us-east-1 by
# default (Alexa calls North American skills there; use eu-west-1 for Europe/India, us-west-2
# for Japan/Australia) — set AWS_REGION to change it. An account limited to other regions
# (AWS's newer projects are fixed to e.g. us-east-2) can keep the radios' connections there and
# put only the function where Alexa wants it: AWS_REGION=us-east-2 LAMBDA_REGION=us-east-1.
# Re-running is safe: it updates the code and keeps the secrets in cloud/out/ (keep that folder
# private; it's in .gitignore).
set -euo pipefail
cd "$(dirname "$0")"
REGION="${AWS_REGION:-us-east-1}"            # the radios' connections (IoT Core) and the codes table
LAMBDA_REGION="${LAMBDA_REGION:-$REGION}"     # the function: must be one Alexa accepts (see above)
# The function's Node.js: the newest Lambda runtime that's out of preview. AWS installs security
# patches within it automatically; for a new major version, change this and re-run (it's applied
# to an existing function too). Node.js 24 is supported until Apr 30, 2028.
NODE_RUNTIME="${NODE_RUNTIME:-nodejs24.x}"
FN="${FUNCTION_NAME:-shantyman-voice}"
ROLE="${FN}-role"
POLICY="shantyman-radios"
OUT=out
mkdir -p "$OUT"
chmod 700 "$OUT"
aws() { command aws --region "$REGION" --output text "$@"; }
awsl() { command aws --region "$LAMBDA_REGION" --output text "$@"; }
say() { printf '\n\033[1m%s\033[0m\n' "$*"; }

ACCOUNT=$(aws sts get-caller-identity --query Account)
say "AWS account $ACCOUNT, region $REGION"
P="arn:aws:iot:$REGION:$ACCOUNT"

# ---- 1. One IoT policy for every radio: each certificate may use only its own thing's topics
#         and shadow (the policy variable is the name of the thing the certificate belongs to).
sed "s|@P@|$P|g" > "$OUT/iot-policy.json" <<'JSON'
{"Version":"2012-10-17","Statement":[
 {"Effect":"Allow","Action":"iot:Connect","Resource":"@P@:client/${iot:Connection.Thing.ThingName}","Condition":{"Bool":{"iot:Connection.Thing.IsAttached":"true"}}},
 {"Effect":"Allow","Action":"iot:Subscribe","Resource":"@P@:topicfilter/shantyman/${iot:Connection.Thing.ThingName}/cmd"},
 {"Effect":"Allow","Action":"iot:Receive","Resource":"@P@:topic/shantyman/${iot:Connection.Thing.ThingName}/cmd"},
 {"Effect":"Allow","Action":"iot:Publish","Resource":"@P@:topic/$aws/things/${iot:Connection.Thing.ThingName}/shadow/update"}]}
JSON
if aws iot get-policy --policy-name "$POLICY" >/dev/null 2>&1; then
  # keep at most a few versions: drop the oldest non-default one before adding
  OLD=$(aws iot list-policy-versions --policy-name "$POLICY" --query 'policyVersions[?isDefaultVersion==`false`].versionId' | tr '\t' '\n' | sort -n | head -1)
  [ "$(aws iot list-policy-versions --policy-name "$POLICY" --query 'length(policyVersions)')" -ge 5 ] && [ -n "$OLD" ] && aws iot delete-policy-version --policy-name "$POLICY" --policy-version-id "$OLD"
  aws iot create-policy-version --policy-name "$POLICY" --policy-document "file://$OUT/iot-policy.json" --set-as-default >/dev/null
else
  aws iot create-policy --policy-name "$POLICY" --policy-document "file://$OUT/iot-policy.json" >/dev/null
fi
IOT_ENDPOINT=$(aws iot describe-endpoint --endpoint-type iot:Data-ATS --query endpointAddress)

# ---- 2. Secrets for account linking (made once, kept in out/secrets.env)
# A service that already runs without its secrets here (a fresh clone, another machine): new ones
# would sign every Alexa and Google link out, so stop. cloud/update-voice.sh updates the code alone.
if [ ! -s "$OUT/secrets.env" ] && awsl lambda get-function --function-name "$FN" >/dev/null 2>&1; then
  echo "The voice service is already set up, but its secrets aren't in $OUT/secrets.env on this machine."
  echo "To update its code: bash cloud/update-voice.sh. (Copy secrets.env here to re-run this script.)"
  exit 1
fi
if [ ! -s "$OUT/secrets.env" ]; then
  r() { openssl rand -base64 "$1" | tr -d '/+=\n' | cut -c1-"$2"; }
  cat > "$OUT/secrets.env" <<ENV
TOKEN_SECRET=$(r 48 48)
ALEXA_CLIENT_ID=shantyman-alexa
ALEXA_CLIENT_SECRET=$(r 36 32)
GOOGLE_CLIENT_ID=shantyman-google
GOOGLE_CLIENT_SECRET=$(r 36 32)
TOKEN_GEN=1
ENV
  chmod 600 "$OUT/secrets.env"
fi
# A code for Amazon's/Google's certification reviewers: it links a pretend demo radio
# (lambda/demo.mjs), never a real one. Needed only while a skill is in certification.
if [ "${REVIEW:-}" = 1 ] && ! grep -q '^REVIEW_CODE=' "$OUT/secrets.env"; then
  echo "REVIEW_CODE=$(LC_ALL=C tr -dc 'ABCDEFGHJKMNPQRSTUVWXYZ23456789' < /dev/urandom | head -c 8)" >> "$OUT/secrets.env"
elif [ "${REVIEW:-}" = 0 ]; then
  sed -i.bak '/^REVIEW_CODE=/d' "$OUT/secrets.env" && rm -f "$OUT/secrets.env.bak"
fi
# shellcheck disable=SC1091
. "$OUT/secrets.env"
REVIEW_CODE=${REVIEW_CODE:-}
# BRAND names the service on the link page and as the devices' maker (default: Shantyman).
BRAND=${BRAND:-}

# ---- 3. The Lambda function's role: logs; radios' shadows and commands; setting radios up
if ! aws iam get-role --role-name "$ROLE" >/dev/null 2>&1; then
  aws iam create-role --role-name "$ROLE" --assume-role-policy-document \
    '{"Version":"2012-10-17","Statement":[{"Effect":"Allow","Principal":{"Service":"lambda.amazonaws.com"},"Action":"sts:AssumeRole"}]}' >/dev/null
  aws iam attach-role-policy --role-name "$ROLE" --policy-arn arn:aws:iam::aws:policy/service-role/AWSLambdaBasicExecutionRole
  sleep 10  # IAM needs a moment before Lambda can use a new role
fi
# One small table: radios, links, link codes and counters (codes and counters delete themselves).
# On-demand billing: at household scale it costs nothing.
CODES_TABLE="${FN}-codes"
if ! aws dynamodb describe-table --table-name "$CODES_TABLE" >/dev/null 2>&1; then
  aws dynamodb create-table --table-name "$CODES_TABLE" --billing-mode PAY_PER_REQUEST \
    --attribute-definitions AttributeName=jti,AttributeType=S --key-schema AttributeName=jti,KeyType=HASH >/dev/null
  aws dynamodb wait table-exists --table-name "$CODES_TABLE"
  aws dynamodb update-time-to-live --table-name "$CODES_TABLE" \
    --time-to-live-specification Enabled=true,AttributeName=exp >/dev/null
fi
CODES_ARN="arn:aws:dynamodb:$REGION:$ACCOUNT:table/$CODES_TABLE"
aws iam put-role-policy --role-name "$ROLE" --policy-name radio-access --policy-document "{\"Version\":\"2012-10-17\",\"Statement\":[
 {\"Effect\":\"Allow\",\"Action\":\"iot:Publish\",\"Resource\":\"$P:topic/shantyman/shantyman-*/cmd\"},
 {\"Effect\":\"Allow\",\"Action\":\"iot:GetThingShadow\",\"Resource\":\"$P:thing/shantyman-*\"},
 {\"Effect\":\"Allow\",\"Action\":\"iot:CreateThing\",\"Resource\":\"$P:thing/shantyman-*\"},
 {\"Effect\":\"Allow\",\"Action\":\"iot:AttachThingPrincipal\",\"Resource\":[\"$P:thing/shantyman-*\",\"$P:cert/*\"]},
 {\"Effect\":\"Allow\",\"Action\":\"iot:AttachPolicy\",\"Resource\":\"$P:cert/*\"},
 {\"Effect\":\"Allow\",\"Action\":\"iot:CreateCertificateFromCsr\",\"Resource\":\"*\"},
 {\"Effect\":\"Allow\",\"Action\":[\"dynamodb:PutItem\",\"dynamodb:GetItem\",\"dynamodb:UpdateItem\",\"dynamodb:DeleteItem\"],\"Resource\":\"$CODES_ARN\"},
 {\"Effect\":\"Allow\",\"Action\":[\"ssm:GetParameter\",\"ssm:GetParameters\"],\"Resource\":\"arn:aws:ssm:$REGION:$ACCOUNT:parameter/shantyman/*\"},
 {\"Effect\":\"Allow\",\"Action\":\"kms:Decrypt\",\"Resource\":\"*\",\"Condition\":{\"StringEquals\":{\"kms:ViaService\":\"ssm.$REGION.amazonaws.com\"}}}]}"
ROLE_ARN=$(aws iam get-role --role-name "$ROLE" --query Role.Arn)

# ---- 4. The function itself
rm -f "$OUT/lambda.zip"
(cd lambda && zip -q -r "../$OUT/lambda.zip" ./*.mjs package.json)
ENVVARS="Variables={IOT_ENDPOINT=$IOT_ENDPOINT,IOT_REGION=$REGION,RADIO_POLICY=$POLICY,TOKEN_SECRET=$TOKEN_SECRET,ALEXA_CLIENT_ID=$ALEXA_CLIENT_ID,ALEXA_CLIENT_SECRET=$ALEXA_CLIENT_SECRET,GOOGLE_CLIENT_ID=$GOOGLE_CLIENT_ID,GOOGLE_CLIENT_SECRET=$GOOGLE_CLIENT_SECRET,TOKEN_GEN=$TOKEN_GEN,CODES_TABLE=$CODES_TABLE,CODES_REGION=$REGION${REVIEW_CODE:+,REVIEW_CODE=$REVIEW_CODE}${BRAND:+,BRAND=$BRAND}${RADIO_DOMAIN:+,RADIO_DOMAIN=$RADIO_DOMAIN}}"
if awsl lambda get-function --function-name "$FN" >/dev/null 2>&1; then
  awsl lambda update-function-code --function-name "$FN" --zip-file "fileb://$OUT/lambda.zip" >/dev/null
  awsl lambda wait function-updated --function-name "$FN"
  # Settings added since (live updates, the edge secret, …) stay: this script's own replace theirs
  # (and no reviewers' code here means none there).
  if command -v jq >/dev/null; then
    OURS=$(printf '%s' "$ENVVARS" | sed 's/^Variables={//; s/}$//' | tr ',' '\n' | jq -R 'split("=") | {(.[0]): (.[1:] | join("="))}' | jq -s add)
    command aws --region "$LAMBDA_REGION" --output json lambda get-function-configuration --function-name "$FN" --query 'Environment.Variables' > "$OUT/env-now.json" 2>/dev/null || echo '{}' > "$OUT/env-now.json"
    jq -n --argjson now "$(cat "$OUT/env-now.json")" --argjson ours "$OURS" --arg dropReview "$([ -z "$REVIEW_CODE" ] && echo 1)" \
      '{Variables: ((($now // {}) | if $dropReview == "1" then del(.REVIEW_CODE) else . end) + $ours)}' > "$OUT/env.json"
    chmod 600 "$OUT/env.json" "$OUT/env-now.json"
    ENVARG="file://$OUT/env.json"
  else
    ENVARG="$ENVVARS"
  fi
  awsl lambda update-function-configuration --function-name "$FN" --runtime "$NODE_RUNTIME" --timeout 15 --environment "$ENVARG" >/dev/null
else
  awsl lambda create-function --function-name "$FN" --runtime "$NODE_RUNTIME" --architectures arm64 \
    --handler index.handler --role "$ROLE_ARN" --zip-file "fileb://$OUT/lambda.zip" \
    --timeout 15 --memory-size 256 --environment "$ENVVARS" >/dev/null
fi
awsl lambda wait function-updated --function-name "$FN"
FN_ARN=$(awsl lambda get-function --function-name "$FN" --query Configuration.FunctionArn)
# Logs are kept 30 days (the privacy policy says so).
awsl logs create-log-group --log-group-name "/aws/lambda/$FN" >/dev/null 2>&1 || true
awsl logs put-retention-policy --log-group-name "/aws/lambda/$FN" --retention-in-days 30

# A public web address for radios setting up, Google's requests and account linking (every
# request is checked: radios by their secret, assistants by a signed token, linking by a code).
if ! awsl lambda get-function-url-config --function-name "$FN" >/dev/null 2>&1; then
  awsl lambda create-function-url-config --function-name "$FN" --auth-type NONE >/dev/null
  awsl lambda add-permission --function-name "$FN" --statement-id public-url --action lambda:InvokeFunctionUrl \
    --principal '*' --function-url-auth-type NONE >/dev/null
  awsl lambda add-permission --function-name "$FN" --statement-id public-url-invoke --action lambda:InvokeFunction \
    --principal '*' --invoked-via-function-url >/dev/null 2>&1 || true   # newer accounts need this too
fi
URL=$(awsl lambda get-function-url-config --function-name "$FN" --query FunctionUrl)
URL="${URL%/}"
# What Alexa and Google are given: the public name in front of the function (cloud/edge), if set up.
PUB="${PUBLIC_URL:-$URL}"
PUB="${PUB%/}"

# Alexa may call the function only from your skill.
if [ -n "${ALEXA_SKILL_ID:-}" ]; then
  awsl lambda remove-permission --function-name "$FN" --statement-id alexa-skill >/dev/null 2>&1 || true
  awsl lambda add-permission --function-name "$FN" --statement-id alexa-skill --action lambda:InvokeFunction \
    --principal alexa-connectedhome.amazon.com --event-source-token "$ALEXA_SKILL_ID" >/dev/null
fi

# ---- 5. What to paste where
{
  echo "SHANTYMAN VOICE SERVICE — $(date)"
  echo
  echo "== Radios =="
  echo "  Voice service address: $URL"
  echo "  (Built into the firmware as VOICE_SERVICE_URL in include/config.h; a radio can also be"
  echo "  pointed elsewhere under Settings → Alexa & Google → Advanced.) Each radio: Settings →"
  echo "  Alexa & Google → Set up voice control, then Get a code for a profile."
  echo
  echo "== Alexa (developer.amazon.com → Alexa → Create skill → Smart Home) =="
  echo "  Default endpoint (Smart Home service endpoint): $FN_ARN"
  echo "  Account linking: Auth Code Grant"
  echo "    Web Authorization URI : $PUB/auth"
  echo "    Access Token URI      : $PUB/token"
  echo "    Client ID             : $ALEXA_CLIENT_ID"
  echo "    Client Secret         : $ALEXA_CLIENT_SECRET"
  echo "    Authentication scheme : HTTP Basic (recommended)"
  echo "    Scope                 : radio"
  echo "  Then run again with ALEXA_SKILL_ID=<the skill ID> ./cloud/deploy.sh"
  [ -n "${ALEXA_SKILL_ID:-}" ] && echo "  (Skill $ALEXA_SKILL_ID is allowed to call the function.)"
  echo
  echo "== Google (console.home.google.com → your project → Cloud-to-cloud → Add integration) =="
  echo "  Fulfillment URL     : $PUB/google"
  echo "  OAuth Client ID     : $GOOGLE_CLIENT_ID"
  echo "  OAuth Client Secret : $GOOGLE_CLIENT_SECRET"
  echo "  Authorization URL   : $PUB/auth"
  echo "  Token URL           : $PUB/token"
  if [ -n "$REVIEW_CODE" ]; then
    echo
    echo "== For certification reviewers only (Testing Instructions): links a pretend demo radio =="
    echo "  Code: $REVIEW_CODE"
    echo "  Remove it after approval: REVIEW=0 ./cloud/deploy.sh"
  fi
} | tee "$OUT/SETUP.txt"
say "Saved to cloud/$OUT/SETUP.txt (private — it holds secrets)."
