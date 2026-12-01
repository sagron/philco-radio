#!/usr/bin/env bash
# Hosting for Shantyman Scapes scene packs: a private S3 bucket behind CloudFront (read-only, HTTPS,
# CORS for the display page). Run in AWS CloudShell (us-east-1). Safe to run again; prints the
# address to put in the display's Settings › Scenes › Scene library.
#
#   bash cloud/scapes-deploy.sh            # create or update
#   bash cloud/scapes-deploy.sh --remove   # take it all down again (empties the bucket)
#
# Upload packs from the computer with:  python3 tools/scapes/scapes.py upload --to s3://$BUCKET/scapes
# Costs: storage ~$0.023/GB-month; CloudFront's free tier covers 1 TB/month of downloads.
set -euo pipefail
REGION=us-east-1
ACCOUNT=$(aws sts get-caller-identity --query Account --output text)
BUCKET=shantyman-scapes-$ACCOUNT
TAG='TagSet=[{Key=project,Value=shantyman}]'
CACHE_OPT=658327ea-f89d-4fab-a63d-7e88639e58f6     # managed: CachingOptimized
ORIGIN_CORS=88a5eaf4-2fd4-4709-b370-b4c650ea3fcf   # managed: CORS-S3Origin
HEADERS_CORS=60669652-455b-4ae9-85a4-c4c02393f86c  # managed: SimpleCORS

dist_id() { aws cloudfront list-distributions --query "DistributionList.Items[?Comment=='Shantyman scene packs'].Id | [0]" --output text 2>/dev/null | grep -v None || true; }

if [[ "${1:-}" == "--remove" ]]; then
  ID=$(dist_id)
  if [[ -n "$ID" ]]; then
    ETAG=$(aws cloudfront get-distribution-config --id "$ID" --query ETag --output text)
    aws cloudfront get-distribution-config --id "$ID" --query DistributionConfig > /tmp/dc.json
    python3 -c "import json;d=json.load(open('/tmp/dc.json'));d['Enabled']=False;json.dump(d,open('/tmp/dc.json','w'))"
    aws cloudfront update-distribution --id "$ID" --if-match "$ETAG" --distribution-config file:///tmp/dc.json >/dev/null
    echo "Disabling CloudFront $ID (takes a few minutes)…"; aws cloudfront wait distribution-deployed --id "$ID"
    ETAG=$(aws cloudfront get-distribution --id "$ID" --query ETag --output text)
    aws cloudfront delete-distribution --id "$ID" --if-match "$ETAG"
  fi
  OAC=$(aws cloudfront list-origin-access-controls --query "OriginAccessControlList.Items[?Name=='shantyman-scapes'].Id | [0]" --output text)
  [[ "$OAC" != "None" ]] && aws cloudfront delete-origin-access-control --id "$OAC" --if-match "$(aws cloudfront get-origin-access-control --id "$OAC" --query ETag --output text)"
  aws s3 rb "s3://$BUCKET" --force 2>/dev/null || true
  echo "Removed."; exit 0
fi

if ! aws s3api head-bucket --bucket "$BUCKET" 2>/dev/null; then
  aws s3api create-bucket --bucket "$BUCKET" --region $REGION >/dev/null
fi
aws s3api put-public-access-block --bucket "$BUCKET" --public-access-block-configuration BlockPublicAcls=true,IgnorePublicAcls=true,BlockPublicPolicy=true,RestrictPublicBuckets=true
aws s3api put-bucket-ownership-controls --bucket "$BUCKET" --ownership-controls 'Rules=[{ObjectOwnership=BucketOwnerEnforced}]'
aws s3api put-bucket-encryption --bucket "$BUCKET" --server-side-encryption-configuration '{"Rules":[{"ApplyServerSideEncryptionByDefault":{"SSEAlgorithm":"AES256"}}]}'
aws s3api put-bucket-tagging --bucket "$BUCKET" --tagging "$TAG"

OAC=$(aws cloudfront list-origin-access-controls --query "OriginAccessControlList.Items[?Name=='shantyman-scapes'].Id | [0]" --output text)
if [[ "$OAC" == "None" ]]; then
  OAC=$(aws cloudfront create-origin-access-control --origin-access-control-config \
    Name=shantyman-scapes,Description="Shantyman scene packs",SigningProtocol=sigv4,SigningBehavior=always,OriginAccessControlOriginType=s3 \
    --query OriginAccessControl.Id --output text)
fi

ID=$(dist_id)
if [[ -z "$ID" ]]; then
  cat > /tmp/dist.json <<JSON
{ "CallerReference": "shantyman-scapes-$(date +%s)", "Comment": "Shantyman scene packs", "Enabled": true,
  "PriceClass": "PriceClass_100", "HttpVersion": "http2and3", "IsIPV6Enabled": true,
  "Origins": { "Quantity": 1, "Items": [ { "Id": "s3", "DomainName": "$BUCKET.s3.$REGION.amazonaws.com",
      "OriginAccessControlId": "$OAC", "S3OriginConfig": { "OriginAccessIdentity": "" } } ] },
  "DefaultCacheBehavior": { "TargetOriginId": "s3", "ViewerProtocolPolicy": "https-only", "Compress": false,
    "AllowedMethods": { "Quantity": 3, "Items": ["GET","HEAD","OPTIONS"], "CachedMethods": { "Quantity": 2, "Items": ["GET","HEAD"] } },
    "CachePolicyId": "$CACHE_OPT", "OriginRequestPolicyId": "$ORIGIN_CORS", "ResponseHeadersPolicyId": "$HEADERS_CORS" } }
JSON
  ID=$(aws cloudfront create-distribution --distribution-config file:///tmp/dist.json --query Distribution.Id --output text)
  aws cloudfront tag-resource --resource "arn:aws:cloudfront::$ACCOUNT:distribution/$ID" --tags 'Items=[{Key=project,Value=shantyman}]'
fi
ARN="arn:aws:cloudfront::$ACCOUNT:distribution/$ID"
aws s3api put-bucket-policy --bucket "$BUCKET" --policy "{\"Version\":\"2012-10-17\",\"Statement\":[{\"Sid\":\"CloudFrontRead\",\"Effect\":\"Allow\",\"Principal\":{\"Service\":\"cloudfront.amazonaws.com\"},\"Action\":\"s3:GetObject\",\"Resource\":\"arn:aws:s3:::$BUCKET/*\",\"Condition\":{\"StringEquals\":{\"AWS:SourceArn\":\"$ARN\"}}}]}"
if ! aws s3api head-object --bucket "$BUCKET" --key scapes/index.json >/dev/null 2>&1; then
  echo '{"version":1,"packs":[]}' | aws s3 cp - "s3://$BUCKET/scapes/index.json" --content-type application/json --cache-control "public, max-age=300"
fi
DOMAIN=$(aws cloudfront get-distribution --id "$ID" --query Distribution.DomainName --output text)
echo
echo "Bucket:        s3://$BUCKET/scapes"
echo "Scene library: https://$DOMAIN/scapes/"
