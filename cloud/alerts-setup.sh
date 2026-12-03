#!/usr/bin/env bash
# Email alerts for the voice service, and a monthly AWS budget. Run in AWS CloudShell:
#   bash cloud/alerts-setup.sh                 set up (asks for the email and the monthly budget)
#   ALERT_EMAIL=you@example.com BUDGET=10 bash cloud/alerts-setup.sh
#   bash cloud/alerts-setup.sh --remove        undo everything this script did
# Safe to run again (it updates what's there). Run again, it reuses the email and budget already set
# up in AWS without asking (publish.sh runs it every time this way).
#
# What it sets up, all free or nearly so:
#   - an SNS topic "shantyman-alerts" with your email on it (AWS emails you once to confirm: click it)
#   - CloudWatch alarms on the voice service, emailed when they trip and when they clear:
#       errors       the function failing (5 or more in 5 minutes)
#       throttled    AWS turning requests away (any, in 5 minutes)
#       busy         more than 5,000 requests in an hour (a flood, or something stuck in a loop)
#       edge secret  the Worker and the voice service disagreeing on their secret (5 or more in
#                    5 minutes): Find my radio and linking stop working until cf-setup.sh is rerun
#   - an AWS Budget for the whole account: emails at 80% of it spent, and when the month's forecast
#     goes over it
set -euo pipefail
FN=${FN:-shantyman-voice}
REGION=${VOICE_REGION:-us-east-1}   # where the function is (not CloudShell's own AWS_REGION)
TOPIC=shantyman-alerts
BUDGET_NAME=shantyman-monthly
LOGS="/aws/lambda/$FN"
say() { printf '\n\033[1m%s\033[0m\n' "$*"; }
die() { printf '\n\033[31m%s\033[0m\n' "$*"; exit 1; }
command -v jq >/dev/null || die "jq is missing"
ACCOUNT=$(aws sts get-caller-identity --query Account --output text) || die "AWS isn't answering (run this in CloudShell)."
ALARMS=("$FN errors" "$FN throttled" "$FN busy" "$FN edge secret")

if [[ "${1:-}" == "--remove" ]]; then
  say "Removing the alerts"
  aws cloudwatch delete-alarms --region "$REGION" --alarm-names "${ALARMS[@]}" 2>/dev/null && echo "  alarms removed" || true
  aws logs delete-metric-filter --region "$REGION" --log-group-name "$LOGS" --filter-name shantyman-edge-mismatch 2>/dev/null && echo "  log filter removed" || true
  arn=$(aws sns list-topics --region "$REGION" --query "Topics[?ends_with(TopicArn, ':$TOPIC')].TopicArn | [0]" --output text 2>/dev/null)
  [[ -n "$arn" && "$arn" != None ]] && aws sns delete-topic --region "$REGION" --topic-arn "$arn" && echo "  email topic removed"
  aws budgets delete-budget --account-id "$ACCOUNT" --budget-name "$BUDGET_NAME" 2>/dev/null && echo "  budget removed" || true
  exit 0
fi

aws lambda get-function --region "$REGION" --function-name "$FN" >/dev/null 2>&1 || die "No function $FN in $REGION (set VOICE_REGION if it's elsewhere)."

# Already set up? Reuse the email on the topic and the budget's amount, so reruns don't ask.
OLD_ARN=$(aws sns list-topics --region "$REGION" --query "Topics[?ends_with(TopicArn, ':$TOPIC')].TopicArn | [0]" --output text 2>/dev/null || true)
OLD_EMAIL=""
[[ -n "$OLD_ARN" && "$OLD_ARN" != None ]] && OLD_EMAIL=$(aws sns list-subscriptions-by-topic --region "$REGION" --topic-arn "$OLD_ARN" \
  --query "Subscriptions[?Protocol=='email'].Endpoint | [0]" --output text 2>/dev/null || true)
[[ "$OLD_EMAIL" == None ]] && OLD_EMAIL=""
OLD_BUDGET=$(aws budgets describe-budget --account-id "$ACCOUNT" --budget-name "$BUDGET_NAME" --query Budget.BudgetLimit.Amount --output text 2>/dev/null || true)
[[ "$OLD_BUDGET" =~ ^[0-9.]+$ ]] && OLD_BUDGET=$(printf '%g' "$OLD_BUDGET") || OLD_BUDGET=""

EMAIL=${ALERT_EMAIL:-$OLD_EMAIL}
if [[ -z "$EMAIL" ]]; then
  [[ -t 0 ]] || die "No alert email yet: run bash cloud/alerts-setup.sh once by itself."
  read -r -p "Email for the alerts: " EMAIL
fi
[[ "$EMAIL" =~ ^[^@[:space:]]+@[^@[:space:]]+\.[^@[:space:]]+$ ]] || die "That doesn't look like an email address."
BUDGET=${BUDGET:-$OLD_BUDGET}
[[ -n "$BUDGET" || ! -t 0 ]] || read -r -p "Monthly AWS budget in US dollars [10]: " BUDGET
BUDGET=${BUDGET:-10}
[[ "$BUDGET" =~ ^[0-9]+(\.[0-9]{1,2})?$ ]] || die "The budget should be a number, like 10 or 25.50."

say "Email topic"
ARN=$(aws sns create-topic --region "$REGION" --name "$TOPIC" --query TopicArn --output text)
subs=$(aws sns list-subscriptions-by-topic --region "$REGION" --topic-arn "$ARN" --query "Subscriptions[?Endpoint=='$EMAIL'].SubscriptionArn" --output text)
if [[ -z "$subs" ]]; then
  aws sns subscribe --region "$REGION" --topic-arn "$ARN" --protocol email --notification-endpoint "$EMAIL" >/dev/null
  echo "  AWS is emailing $EMAIL to confirm: click the link in it, or no alerts arrive"
elif [[ "$subs" == PendingConfirmation ]]; then
  echo "  still waiting for you to confirm the email to $EMAIL (check spam)"
else
  echo "  $EMAIL is on it"
fi

say "Alarms on the voice service"
alarm() {  # name, metric, namespace, statistic, period, threshold, description, [dimension]
  local dims=()
  [[ -n "${8:-}" ]] && dims=(--dimensions "Name=FunctionName,Value=$FN")
  aws cloudwatch put-metric-alarm --region "$REGION" --alarm-name "$1" --metric-name "$2" --namespace "$3" \
    --statistic "$4" --period "$5" --evaluation-periods 1 --threshold "$6" --comparison-operator GreaterThanOrEqualToThreshold \
    --treat-missing-data notBreaching --alarm-description "$7" --alarm-actions "$ARN" --ok-actions "$ARN" "${dims[@]}"
  echo "  $1"
}
alarm "$FN errors" Errors AWS/Lambda Sum 300 5 "The Shantyman voice service is failing: check its log in CloudWatch." fn
alarm "$FN throttled" Throttles AWS/Lambda Sum 300 1 "AWS is turning away requests to the Shantyman voice service." fn
alarm "$FN busy" Invocations AWS/Lambda Sum 3600 5000 "Over 5,000 requests to the Shantyman voice service in an hour: a flood, or something stuck in a loop." fn
# The voice service logs "edge secret mismatch" when the Worker's secret doesn't match its own.
aws logs put-metric-filter --region "$REGION" --log-group-name "$LOGS" --filter-name shantyman-edge-mismatch \
  --filter-pattern '"edge secret mismatch"' \
  --metric-transformations metricName=EdgeSecretMismatch,metricNamespace=Shantyman,metricValue=1,defaultValue=0 2>/dev/null \
  || echo "  (no log group yet: rerun after the voice service has had a request)"
alarm "$FN edge secret" EdgeSecretMismatch Shantyman Sum 300 5 "The Cloudflare Worker and the voice service disagree on their secret: rerun cloud/cf-setup.sh."

say "Monthly budget: \$$BUDGET for the whole AWS account"
budget=$(jq -cn --arg n "$BUDGET_NAME" --arg a "$BUDGET" '{BudgetName: $n, BudgetLimit: {Amount: $a, Unit: "USD"}, TimeUnit: "MONTHLY", BudgetType: "COST"}')
notes=$(jq -cn --arg e "$EMAIL" '[
  {Notification: {NotificationType: "ACTUAL", ComparisonOperator: "GREATER_THAN", Threshold: 80, ThresholdType: "PERCENTAGE"}, Subscribers: [{SubscriptionType: "EMAIL", Address: $e}]},
  {Notification: {NotificationType: "FORECASTED", ComparisonOperator: "GREATER_THAN", Threshold: 100, ThresholdType: "PERCENTAGE"}, Subscribers: [{SubscriptionType: "EMAIL", Address: $e}]}]')
if [[ "$BUDGET" == "$OLD_BUDGET" && "$EMAIL" == "$OLD_EMAIL" ]]; then
  echo "  already set (\$$BUDGET, $EMAIL)"
else
aws budgets delete-budget --account-id "$ACCOUNT" --budget-name "$BUDGET_NAME" >/dev/null 2>&1 || true  # replace, so a new amount or email takes
aws budgets create-budget --account-id "$ACCOUNT" --budget "$budget" --notifications-with-subscribers "$notes" \
  && echo "  emails $EMAIL at 80% spent, and when the month's forecast goes over" \
  || echo "  couldn't create it (Billing › Budgets needs IAM access to billing, or an admin user)"
fi

say "Done"
echo "Confirm the email from AWS if you haven't. To test an alarm:"
echo "  aws cloudwatch set-alarm-state --region $REGION --alarm-name \"$FN errors\" --state-value ALARM --state-reason test"
