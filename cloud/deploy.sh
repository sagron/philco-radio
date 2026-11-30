#!/usr/bin/env bash
# Voice control for the radio: sets up (or updates) everything on AWS in one go.
#
#   ./cloud/deploy.sh                       first run: makes the thing, its certificate, the
#                                           Lambda function and the secrets
#   ALEXA_SKILL_ID=amzn1.ask.skill.… ./cloud/deploy.sh
#                                           after creating the Alexa skill: lets it call Lambda
#
# Needs the AWS CLI v2 (signed in: `aws configure`), zip and openssl. Region: us-east-1 by
# default (Alexa calls North American skills there; use eu-west-1 for Europe/India, us-west-2
# for Japan/Australia) — set AWS_REGION to change it. An account limited to other regions
# (AWS's newer projects are fixed to e.g. us-east-2) can keep the radio's connection there and
# put only the function where Alexa wants it: AWS_REGION=us-east-2 LAMBDA_REGION=us-east-1.
# Re-running is safe: it updates the code
# and keeps the certificate and secrets in cloud/out/ (keep that folder private; it's in
# .gitignore).
set -euo pipefail
cd "$(dirname "$0")"
REGION="${AWS_REGION:-us-east-1}"            # the radio's connection (IoT Core) and the codes table
LAMBDA_REGION="${LAMBDA_REGION:-$REGION}"     # the function: must be one Alexa accepts (see below)
# The function's Node.js: the newest Lambda runtime that's out of preview. AWS installs security
# patches within it automatically; for a new major version, change this and re-run (it's applied
# to an existing function too). Node.js 24 is supported until Apr 30, 2028.
NODE_RUNTIME="${NODE_RUNTIME:-nodejs24.x}"
THING="${THING_NAME:-shantyman-radio}"
FN="${FUNCTION_NAME:-shantyman-voice}"
ROLE="${FN}-role"
POLICY="${THING}-policy"
OUT=out
mkdir -p "$OUT"
chmod 700 "$OUT"
aws() { command aws --region "$REGION" --output text "$@"; }
awsl() { command aws --region "$LAMBDA_REGION" --output text "$@"; }
say() { printf '\n\033[1m%s\033[0m\n' "$*"; }

ACCOUNT=$(aws sts get-caller-identity --query Account)
say "AWS account $ACCOUNT, region $REGION"

# ---- 1. The radio's identity in AWS IoT Core: a thing, a certificate, and a policy that lets
#         it use only its own topics.
aws iot describe-thing --thing-name "$THING" >/dev/null 2>&1 || aws iot create-thing --thing-name "$THING" >/dev/null
P="arn:aws:iot:$REGION:$ACCOUNT"
cat > "$OUT/iot-policy.json" <<JSON
{"Version":"2012-10-17","Statement":[
 {"Effect":"Allow","Action":"iot:Connect","Resource":"$P:client/$THING"},
 {"Effect":"Allow","Action":"iot:Subscribe","Resource":"$P:topicfilter/shantyman/$THING/cmd"},
 {"Effect":"Allow","Action":"iot:Receive","Resource":"$P:topic/shantyman/$THING/cmd"},
 {"Effect":"Allow","Action":"iot:Publish","Resource":"$P:topic/\$aws/things/$THING/shadow/update"}]}
JSON
if aws iot get-policy --policy-name "$POLICY" >/dev/null 2>&1; then
  # keep at most a few versions: drop the oldest non-default one before adding
  OLD=$(aws iot list-policy-versions --policy-name "$POLICY" --query 'policyVersions[?isDefaultVersion==`false`].versionId' | tr '\t' '\n' | sort -n | head -1)
  [ "$(aws iot list-policy-versions --policy-name "$POLICY" --query 'length(policyVersions)')" -ge 5 ] && [ -n "$OLD" ] && aws iot delete-policy-version --policy-name "$POLICY" --policy-version-id "$OLD"
  aws iot create-policy-version --policy-name "$POLICY" --policy-document "file://$OUT/iot-policy.json" --set-as-default >/dev/null
else
  aws iot create-policy --policy-name "$POLICY" --policy-document "file://$OUT/iot-policy.json" >/dev/null
fi
if [ ! -s "$OUT/radio-cert.pem" ]; then
  CERT_ARN=$(aws iot create-keys-and-certificate --set-as-active \
    --certificate-pem-outfile "$OUT/radio-cert.pem" --private-key-outfile "$OUT/radio-key.pem" --query certificateArn)
  echo "$CERT_ARN" > "$OUT/radio-cert.arn"
  aws iot attach-policy --policy-name "$POLICY" --target "$CERT_ARN"
  aws iot attach-thing-principal --thing-name "$THING" --principal "$CERT_ARN"
  chmod 600 "$OUT"/radio-*.pem
fi
IOT_ENDPOINT=$(aws iot describe-endpoint --endpoint-type iot:Data-ATS --query endpointAddress)

# ---- 2. Secrets for account linking (made once, kept in out/secrets.env)
if [ ! -s "$OUT/secrets.env" ]; then
  r() { openssl rand -base64 "$1" | tr -d '/+=\n' | cut -c1-"$2"; }
  cat > "$OUT/secrets.env" <<ENV
TOKEN_SECRET=$(r 48 48)
LINK_PASSWORD=$(r 24 20)
ALEXA_CLIENT_ID=shantyman-alexa
ALEXA_CLIENT_SECRET=$(r 36 32)
GOOGLE_CLIENT_ID=shantyman-google
GOOGLE_CLIENT_SECRET=$(r 36 32)
TOKEN_GEN=1
ENV
  chmod 600 "$OUT/secrets.env"
fi
# A review password links Amazon's/Google's certification reviewers to a pretend demo radio
# (lambda/demo.mjs), never the real one: REVIEW=1 adds one, REVIEW=0 removes it (ending every
# demo link). Needed only while the skill is in certification.
if [ "${REVIEW:-}" = 1 ] && ! grep -q '^REVIEW_PASSWORD=' "$OUT/secrets.env"; then
  echo "REVIEW_PASSWORD=$(openssl rand -base64 24 | tr -d '/+=\n' | cut -c1-16)" >> "$OUT/secrets.env"
elif [ "${REVIEW:-}" = 0 ]; then
  sed -i.bak '/^REVIEW_PASSWORD=/d' "$OUT/secrets.env" && rm -f "$OUT/secrets.env.bak"
fi
# shellcheck disable=SC1091
. "$OUT/secrets.env"
REVIEW_PASSWORD=${REVIEW_PASSWORD:-}
# BRAND names the service on the link page and as the devices' maker (default: Shantyman).
BRAND=${BRAND:-}

# ---- 3. The Lambda function's role: logs, reading the radio's shadow, sending it commands
if ! aws iam get-role --role-name "$ROLE" >/dev/null 2>&1; then
  aws iam create-role --role-name "$ROLE" --assume-role-policy-document \
    '{"Version":"2012-10-17","Statement":[{"Effect":"Allow","Principal":{"Service":"lambda.amazonaws.com"},"Action":"sts:AssumeRole"}]}' >/dev/null
  aws iam attach-role-policy --role-name "$ROLE" --policy-arn arn:aws:iam::aws:policy/service-role/AWSLambdaBasicExecutionRole
  sleep 10  # IAM needs a moment before Lambda can use a new role
fi
# Account-linking codes work once: this small table remembers the used ones (each row deletes
# itself after about an hour). On-demand billing: a handful of writes a year costs nothing.
CODES_TABLE="${FN}-codes"
if ! aws dynamodb describe-table --table-name "$CODES_TABLE" >/dev/null 2>&1; then
  aws dynamodb create-table --table-name "$CODES_TABLE" --billing-mode PAY_PER_REQUEST \
    --attribute-definitions AttributeName=jti,AttributeType=S --key-schema AttributeName=jti,KeyType=HASH >/dev/null
  aws dynamodb wait table-exists --table-name "$CODES_TABLE"
  aws dynamodb update-time-to-live --table-name "$CODES_TABLE" \
    --time-to-live-specification Enabled=true,AttributeName=exp >/dev/null
fi
CODES_ARN="arn:aws:dynamodb:$REGION:$ACCOUNT:table/$CODES_TABLE"
aws iam put-role-policy --role-name "$ROLE" --policy-name radio-access --policy-document \
  "{\"Version\":\"2012-10-17\",\"Statement\":[{\"Effect\":\"Allow\",\"Action\":\"iot:Publish\",\"Resource\":\"$P:topic/shantyman/$THING/cmd\"},{\"Effect\":\"Allow\",\"Action\":\"iot:GetThingShadow\",\"Resource\":\"$P:thing/$THING\"},{\"Effect\":\"Allow\",\"Action\":[\"dynamodb:PutItem\",\"dynamodb:GetItem\",\"dynamodb:UpdateItem\"],\"Resource\":\"$CODES_ARN\"}]}"
ROLE_ARN=$(aws iam get-role --role-name "$ROLE" --query Role.Arn)

# ---- 4. The function itself
rm -f "$OUT/lambda.zip"
(cd lambda && zip -q -r "../$OUT/lambda.zip" ./*.mjs package.json)
ENVVARS="Variables={IOT_ENDPOINT=$IOT_ENDPOINT,THING_NAME=$THING,TOKEN_SECRET=$TOKEN_SECRET,LINK_PASSWORD=$LINK_PASSWORD,ALEXA_CLIENT_ID=$ALEXA_CLIENT_ID,ALEXA_CLIENT_SECRET=$ALEXA_CLIENT_SECRET,GOOGLE_CLIENT_ID=$GOOGLE_CLIENT_ID,GOOGLE_CLIENT_SECRET=$GOOGLE_CLIENT_SECRET,TOKEN_GEN=$TOKEN_GEN,CODES_TABLE=$CODES_TABLE,CODES_REGION=$REGION,IOT_REGION=$REGION${REVIEW_PASSWORD:+,REVIEW_PASSWORD=$REVIEW_PASSWORD}${BRAND:+,BRAND=$BRAND}}"
if awsl lambda get-function --function-name "$FN" >/dev/null 2>&1; then
  awsl lambda update-function-code --function-name "$FN" --zip-file "fileb://$OUT/lambda.zip" >/dev/null
  awsl lambda wait function-updated --function-name "$FN"
  awsl lambda update-function-configuration --function-name "$FN" --runtime "$NODE_RUNTIME" --environment "$ENVVARS" >/dev/null
else
  awsl lambda create-function --function-name "$FN" --runtime "$NODE_RUNTIME" --architectures arm64 \
    --handler index.handler --role "$ROLE_ARN" --zip-file "fileb://$OUT/lambda.zip" \
    --timeout 8 --memory-size 256 --environment "$ENVVARS" >/dev/null
fi
awsl lambda wait function-updated --function-name "$FN"
FN_ARN=$(awsl lambda get-function --function-name "$FN" --query Configuration.FunctionArn)
# Logs are kept 30 days (the privacy policy says so).
awsl logs create-log-group --log-group-name "/aws/lambda/$FN" >/dev/null 2>&1 || true
awsl logs put-retention-policy --log-group-name "/aws/lambda/$FN" --retention-in-days 30

# A public web address for Google's requests and for account linking (the function checks a
# signed token on every request; the linking page needs the link password).
if ! awsl lambda get-function-url-config --function-name "$FN" >/dev/null 2>&1; then
  awsl lambda create-function-url-config --function-name "$FN" --auth-type NONE >/dev/null
  awsl lambda add-permission --function-name "$FN" --statement-id public-url --action lambda:InvokeFunctionUrl \
    --principal '*' --function-url-auth-type NONE >/dev/null
  awsl lambda add-permission --function-name "$FN" --statement-id public-url-invoke --action lambda:InvokeFunction \
    --principal '*' --invoked-via-function-url >/dev/null 2>&1 || true   # newer accounts need this too
fi
URL=$(awsl lambda get-function-url-config --function-name "$FN" --query FunctionUrl)
URL="${URL%/}"

# Alexa may call the function only from your skill.
if [ -n "${ALEXA_SKILL_ID:-}" ]; then
  awsl lambda remove-permission --function-name "$FN" --statement-id alexa-skill >/dev/null 2>&1 || true
  awsl lambda add-permission --function-name "$FN" --statement-id alexa-skill --action lambda:InvokeFunction \
    --principal alexa-connectedhome.amazon.com --event-source-token "$ALEXA_SKILL_ID" >/dev/null
fi

# ---- 5. What to paste where
{
  echo "SHANTYMAN VOICE CONTROL — $(date)"
  echo
  echo "== Radio: Setup → Alexa & Google =="
  echo "  AWS IoT endpoint : $IOT_ENDPOINT"
  echo "  Thing name       : $THING"
  echo "  Certificate      : paste cloud/$OUT/radio-cert.pem"
  echo "  Private key      : paste cloud/$OUT/radio-key.pem"
  echo
  echo "== Alexa (developer.amazon.com → Alexa → Create skill → Smart Home) =="
  echo "  Default endpoint (Smart Home service endpoint): $FN_ARN"
  echo "  Account linking: Auth Code Grant"
  echo "    Web Authorization URI : $URL/auth"
  echo "    Access Token URI      : $URL/token"
  echo "    Client ID             : $ALEXA_CLIENT_ID"
  echo "    Client Secret         : $ALEXA_CLIENT_SECRET"
  echo "    Authentication scheme : HTTP Basic (recommended)"
  echo "    Scope                 : radio"
  echo "  Then run again with ALEXA_SKILL_ID=<the skill ID> ./cloud/deploy.sh"
  [ -n "${ALEXA_SKILL_ID:-}" ] && echo "  (Skill $ALEXA_SKILL_ID is allowed to call the function.)"
  echo
  echo "== Google (console.home.google.com → your project → Cloud-to-cloud → Add integration) =="
  echo "  Fulfillment URL     : $URL/google"
  echo "  OAuth Client ID     : $GOOGLE_CLIENT_ID"
  echo "  OAuth Client Secret : $GOOGLE_CLIENT_SECRET"
  echo "  Authorization URL   : $URL/auth"
  echo "  Token URL           : $URL/token"
  echo
  echo "== When the Alexa or Google Home app asks for the link password =="
  echo "  $LINK_PASSWORD"
  if [ -n "$REVIEW_PASSWORD" ]; then
    echo
    echo "== For certification reviewers only (Testing Instructions): links a pretend demo radio =="
    echo "  $REVIEW_PASSWORD"
    echo "  Remove it after approval: REVIEW=0 ./cloud/deploy.sh"
  fi
} | tee "$OUT/SETUP.txt"
say "Saved to cloud/$OUT/SETUP.txt (private — it holds secrets)."
