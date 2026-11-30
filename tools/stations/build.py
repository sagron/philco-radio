#!/usr/bin/env python3
"""Build per-country broadcast station lists for the radio's "local stations" feature.

Each country's regulator publishes its list differently (CSV, a ZIP of dBASE files, an Excel
workbook, British grid references…). This turns each into the same small pipe-separated file,
one station per line, that the radio streams and filters by distance:

    band|khz|call|name|city|region|lat|lon|kw|hours

  band   FM or AM
  khz    frequency in kHz (FM 101.1 MHz = 101100)
  call   call sign or the regulator's station id (what the radio searches streams by when
         there's no name)
  name   station / programme name when the list has one
  city, region   where it serves
  lat, lon       transmitter, WGS84 decimal degrees
  kw     power in kW (ERP, or AM transmitter power)
  hours  Unlimited, or Daytime for AM stations licensed only by day

Runs weekly in GitHub Actions (.github/workflows/stations.yml); the files are published on the
`station-data` branch, and a radio downloads only the file for the country it's in (the US
uses the FCC's own live search instead). Standard library only, plus openpyxl for Excel.

    python3 tools/stations/build.py out/
"""
import csv
import io
import json
import math
import re
import struct
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

UA = "ShantymanRadio-station-lists/1.0 (+https://github.com/sagron/shantyman-radio)"


def get(url, timeout=120, tries=2):
    last = None
    for attempt in range(tries):
        req = urllib.request.Request(url, headers={"User-Agent": UA, "Accept": "*/*"})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return r.read()
        except urllib.error.HTTPError as ex:
            if ex.code in (401, 403, 404):
                raise  # turned away — retrying won't change that
            last = ex
        except Exception as ex:  # noqa: BLE001
            last = ex
        print(f"  fetch {url} (try {attempt + 1}): {last}", flush=True)
        time.sleep(10)
    raise last


def links(page_url, pattern):
    """Absolute links on a page whose href matches pattern (regex)."""
    html = get(page_url).decode("utf-8", "replace")
    out = []
    for href in re.findall(r'href="([^"]+)"', html):
        if re.search(pattern, href, re.I):
            out.append(urllib.request.urljoin(page_url, href.replace("&amp;", "&")))
    return out


def clean(s):
    return re.sub(r"\s+", " ", str(s or "").replace("|", "/")).strip()


def line(band, khz, call, name, city, region, lat, lon, kw, hours="Unlimited"):
    if not (-90 <= lat <= 90 and -180 <= lon <= 180) or (abs(lat) < 1e-6 and abs(lon) < 1e-6):
        return None
    if band == "FM" and not (64000 <= khz <= 108100):
        return None
    if band == "AM" and not (520 <= khz <= 1710):
        return None
    return "|".join([band, str(int(round(khz))), clean(call), clean(name), clean(city), clean(region),
                     f"{lat:.5f}", f"{lon:.5f}", f"{max(kw, 0):.3f}".rstrip("0").rstrip("."), hours])


def num(s, default=0.0):
    try:
        return float(str(s).strip().replace(",", ".")) if str(s).strip() else default
    except ValueError:
        return default


def dms(v):
    """dd mm ss / ddmmss / decimal → decimal degrees (sign kept)."""
    s = str(v).strip()
    if not s:
        return None
    m = re.match(r"^(-?)(\d+)[°\s:]+(\d+)['\s:]+(\d+(?:\.\d+)?)\"?\s*([NSEW]?)$", s, re.I)
    if m:
        d = int(m.group(2)) + int(m.group(3)) / 60 + float(m.group(4)) / 3600
        return -d if m.group(1) or m.group(5).upper() in ("S", "W") else d
    try:
        return float(s.replace(",", "."))
    except ValueError:
        return None


def packed_dms(n, deg_digits):
    """ISED style: 453015 → 45°30'15"."""
    n = int(num(n))
    s = str(abs(n)).rjust(deg_digits + 4, "0")
    d, m, sec = int(s[:-4]), int(s[-4:-2]), int(s[-2:])
    return d + m / 60 + sec / 3600


def header_index(headers, *alternatives):
    """Index of the first header containing any of the alternatives (case/accents ignored)."""
    norm = [re.sub(r"[^a-z0-9]", "", strip_accents(h).lower()) for h in headers]
    for alt in alternatives:
        a = re.sub(r"[^a-z0-9]", "", alt.lower())
        for i, h in enumerate(norm):
            if h == a:
                return i
    for alt in alternatives:
        a = re.sub(r"[^a-z0-9]", "", alt.lower())
        for i, h in enumerate(norm):
            if a and a in h:
                return i
    return None


def strip_accents(s):
    import unicodedata
    return "".join(c for c in unicodedata.normalize("NFD", str(s)) if unicodedata.category(c) != "Mn")


# --------------------------------------------------------------------------- United Kingdom
# Ofcom, "Technical parameters for broadcast radio transmitters" (VHF and MF CSVs).
# Open Government Licence v3.0. Locations are OS National Grid references.

def osgb_to_wgs84(e, n):
    # OS grid → OSGB36 lat/lon (Airy 1830, Transverse Mercator), then Helmert to WGS84.
    a, b = 6377563.396, 6356256.909
    F0, lat0, lon0, N0, E0 = 0.9996012717, math.radians(49), math.radians(-2), -100000, 400000
    e2 = 1 - (b * b) / (a * a)
    nn = (a - b) / (a + b)
    lat, M = lat0, 0
    while True:
        lat = (n - N0 - M) / (a * F0) + lat
        M = b * F0 * ((1 + nn + 5 / 4 * nn**2 + 5 / 4 * nn**3) * (lat - lat0)
                      - (3 * nn + 3 * nn**2 + 21 / 8 * nn**3) * math.sin(lat - lat0) * math.cos(lat + lat0)
                      + (15 / 8 * nn**2 + 15 / 8 * nn**3) * math.sin(2 * (lat - lat0)) * math.cos(2 * (lat + lat0))
                      - 35 / 24 * nn**3 * math.sin(3 * (lat - lat0)) * math.cos(3 * (lat + lat0)))
        if abs(n - N0 - M) < 0.00001:
            break
    sl, cl, tl = math.sin(lat), math.cos(lat), math.tan(lat)
    nu = a * F0 / math.sqrt(1 - e2 * sl**2)
    rho = a * F0 * (1 - e2) * (1 - e2 * sl**2) ** -1.5
    eta2 = nu / rho - 1
    VII, VIII = tl / (2 * rho * nu), tl / (24 * rho * nu**3) * (5 + 3 * tl**2 + eta2 - 9 * tl**2 * eta2)
    IX = tl / (720 * rho * nu**5) * (61 + 90 * tl**2 + 45 * tl**4)
    X, XI = 1 / (cl * nu), 1 / (cl * 6 * nu**3) * (nu / rho + 2 * tl**2)
    XII = 1 / (cl * 120 * nu**5) * (5 + 28 * tl**2 + 24 * tl**4)
    XIIA = 1 / (cl * 5040 * nu**7) * (61 + 662 * tl**2 + 1320 * tl**4 + 720 * tl**6)
    dE = e - E0
    lat1 = lat - VII * dE**2 + VIII * dE**4 - IX * dE**6
    lon1 = lon0 + X * dE - XI * dE**3 + XII * dE**5 - XIIA * dE**7
    # Helmert OSGB36 → WGS84
    x1, y1, z1 = _to_cart(lat1, lon1, a, b)
    tx, ty, tz, s = 446.448, -125.157, 542.060, -20.4894e-6
    rx, ry, rz = (math.radians(v / 3600) for v in (0.1502, 0.2470, 0.8421))
    x2 = tx + (1 + s) * x1 - rz * y1 + ry * z1
    y2 = ty + rz * x1 + (1 + s) * y1 - rx * z1
    z2 = tz - ry * x1 + rx * y1 + (1 + s) * z1
    return _from_cart(x2, y2, z2, 6378137.0, 6356752.3142)


def _to_cart(lat, lon, a, b):
    e2 = 1 - (b * b) / (a * a)
    nu = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
    return nu * math.cos(lat) * math.cos(lon), nu * math.cos(lat) * math.sin(lon), (1 - e2) * nu * math.sin(lat)


def _from_cart(x, y, z, a, b):
    e2 = 1 - (b * b) / (a * a)
    p = math.sqrt(x * x + y * y)
    lat = math.atan2(z, p * (1 - e2))
    for _ in range(10):
        nu = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
        lat = math.atan2(z + e2 * nu * math.sin(lat), p)
    return math.degrees(lat), math.degrees(math.atan2(y, x))


def ngr_to_en(ref):
    ref = re.sub(r"\s+", "", str(ref)).upper()
    m = re.match(r"^([A-HJ-Z]{2})(\d*)$", ref)
    if not m or len(m.group(2)) % 2:
        return None
    letters, digits = m.group(1), m.group(2)
    l1, l2 = ord(letters[0]) - 65, ord(letters[1]) - 65
    if l1 > 7: l1 -= 1
    if l2 > 7: l2 -= 1
    e100k = ((l1 - 2) % 5) * 5 + (l2 % 5)
    n100k = (19 - (l1 // 5) * 5) - (l2 // 5)
    half = len(digits) // 2
    if half == 0:
        e, n = 0, 0
    else:
        e = int(digits[:half]) * 10 ** (5 - half)
        n = int(digits[half:]) * 10 ** (5 - half)
    return e100k * 100000 + e, n100k * 100000 + n


def build_gb(log):
    page = "https://www.ofcom.org.uk/spectrum/information/radio-tech-parameters"
    found = []
    try:
        found = links(page, r"\.csv(\?|$)")
    except Exception as ex:  # noqa: BLE001
        log(f"GB: page fetch failed: {ex}")
    log(f"GB: CSV links on the Ofcom page: {found}")
    vhf = [u for u in found if re.search(r"vhf|fm", u, re.I)] or ["https://www.ofcom.org.uk/__data/assets/file/0020/91307/TxParamsVHF.csv"]
    mf = [u for u in found if re.search(r"\bam\b|mf|txparamsam", u, re.I)] or ["https://www.ofcom.org.uk/__data/assets/file/0019/91306/TxParamsAM.csv"]
    out = []
    for band, url in (("FM", vhf[0]), ("AM", mf[0])):
        rows = list(csv.reader(io.StringIO(get(url).decode("utf-8-sig", "replace"))))
        hi = next(i for i, r in enumerate(rows) if header_index(r, "Frequency") is not None and header_index(r, "NGR") is not None)
        h = rows[hi]
        log(f"GB {band}: {url} headers: {h}")
        iF, iN, iSt, iA = header_index(h, "Frequency"), header_index(h, "NGR"), header_index(h, "Station"), header_index(h, "Area")
        iPS = header_index(h, "PS Name", "Programme service")
        iP = header_index(h, "In-Use ERP Total", "In-use ERP/HP", "In-Use Max ERP", "ERP", "EMRP")
        iPv = header_index(h, "In-use ERP/VP")
        for r in rows[hi + 1:]:
            if len(r) <= max(iF, iN):
                continue
            en = ngr_to_en(r[iN])
            if not en:
                continue
            lat, lon = osgb_to_wgs84(*en)
            f = num(r[iF])
            khz = f * 1000 if band == "FM" else f
            kw = num(r[iP]) if iP is not None else 0
            if iPv is not None:
                kw = max(kw, num(r[iPv]))
            kw = kw / 1000 if kw > 500 else kw  # Ofcom lists kW; guard against W
            name = clean(r[iSt]) if iSt is not None else ""
            ps = clean(r[iPS]) if iPS is not None else ""
            l = line(band, khz, name or ps, name or ps, r[iA] if iA is not None else "", "UK", lat, lon, kw)
            if l:
                out.append(l)
    return out, "Ofcom, Technical parameters for broadcast radio transmitters (Open Government Licence v3.0)"


# --------------------------------------------------------------------------- Canada
# ISED Broadcasting database extract (baserad.zip: dBASE III files). Open Government Licence – Canada.

def read_dbf(data):
    n, hlen, rlen = struct.unpack("<xxxxIHH", data[:12])
    fields, pos = [], 32
    while data[pos] != 0x0D:
        name = data[pos:pos + 11].split(b"\0")[0].decode("ascii", "replace")
        ftype, flen = chr(data[pos + 11]), data[pos + 16]
        fields.append((name, ftype, flen))
        pos += 32
    rows = []
    for i in range(n):
        rec = data[hlen + i * rlen: hlen + (i + 1) * rlen]
        if not rec or rec[0:1] == b"*":  # deleted
            continue
        off, row = 1, {}
        for name, ftype, flen in fields:
            row[name] = rec[off:off + flen].decode("latin-1").strip()
            off += flen
        rows.append(row)
    return rows


CA_PROVINCES = {"AB", "BC", "MB", "NB", "NL", "NF", "NS", "NT", "NU", "ON", "PE", "QC", "PQ", "SK", "YT"}


def build_ca(log):
    z = zipfile.ZipFile(io.BytesIO(get("https://www.ic.gc.ca/engineering/BC_DBF_FILES/baserad.zip")))
    names = {n.upper().split("/")[-1]: n for n in z.namelist()}
    log(f"CA: files {sorted(names)[:40]}")
    out, banners = [], {}
    for band, fname in (("FM", "FMSTATIO.DBF"), ("AM", "AMSTATIO.DBF")):
        rows = read_dbf(z.read(names[fname]))
        log(f"CA {band}: {len(rows)} records; fields {list(rows[0].keys()) if rows else []}")
        for r in rows:
            prov = r.get("PROVINCE", "").upper()
            if prov not in CA_PROVINCES:
                continue  # the extract also carries US stations near the border
            status = (r.get("BANNER") if band == "FM" else r.get("STATUS1") or r.get("BANNER") or "").upper()
            banners[status] = banners.get(status, 0) + 1
            if status not in ("OP", "AU", "A", "O"):  # operating / authorized
                continue
            lat = packed_dms(r.get("LATITUDE", 0), 2)
            lon = -packed_dms(r.get("LONGITUDE", 0), 3)
            if band == "FM":
                khz = num(r.get("FREQUENCY")) * 1000
                kw = max(num(r.get("ERPHAV")), num(r.get("ERPVAV")), num(r.get("ERPHPK")), num(r.get("ERPVPK"))) / 1000
                hours = "Unlimited"
            else:
                khz = num(r.get("FREQUENCY"))
                kw = max(num(r.get("POWERDAY")), num(r.get("POWERNIGHT"))) / 1000
                hours = "Unlimited" if num(r.get("POWERNIGHT")) > 0 else "Daytime"
            l = line(band, khz, r.get("CALL_SIGN", ""), "", r.get("CITY", "").title(), prov, lat, lon, kw, hours)
            if l:
                out.append(l)
    log(f"CA: status codes seen {banners}")
    return out, "Innovation, Science and Economic Development Canada, Broadcasting database (Open Government Licence – Canada)"


# --------------------------------------------------------------------------- Australia
# ACMA, Broadcast transmitter data (Excel). Creative Commons Attribution.

def build_au(log):
    import openpyxl
    zips = []
    try:  # the regulator's page names the current file …
        html = get("https://www.acma.gov.au/list-transmitters-licence-broadcast", timeout=30, tries=1).decode("utf-8", "replace")
        zips = [urllib.request.urljoin("https://www.acma.gov.au/", h.replace("&amp;", "&"))
                for h in re.findall(r'href="([^"]+)"', html) if re.search(r"BroadcastTransmitterExcel.*\.zip", h, re.I)]
    except Exception as ex:  # noqa: BLE001
        log(f"AU: ACMA page: {ex}")
    try:  # … and the government data portal lists it too (and answers when that page doesn't)
        pkg = json.loads(get("https://data.gov.au/data/api/3/action/package_show"
                             "?id=https-acma-govcms-gov-au-list-transmitters-licence-broadcast-data-files", timeout=60))
        for res in pkg["result"]["resources"]:
            u = res.get("url", "")
            if re.search(r"BroadcastTransmitterExcel.*\.zip", u, re.I) and u not in zips:
                zips.append(u)
    except Exception as ex:  # noqa: BLE001
        log(f"AU: data.gov.au: {ex}")
    zips.sort(key=lambda u: re.findall(r"/(20\d\d-\d\d)/", u) or [""], reverse=True)  # newest first
    log(f"AU: {zips}")
    data = None
    for u in zips:
        try:
            data = get(u, timeout=60, tries=1)  # it answers quickly or not at all
            break
        except Exception as ex:  # noqa: BLE001
            log(f"AU: {u}: {ex}")
    if data is None:
        raise RuntimeError("no copy of the ACMA file could be downloaded")
    z = zipfile.ZipFile(io.BytesIO(data))
    out = []
    for n in z.namelist():
        if not n.lower().endswith((".xlsx", ".xlsm")):
            continue
        wb = openpyxl.load_workbook(io.BytesIO(z.read(n)), read_only=True, data_only=True)
        for ws in wb.worksheets:
            rows = ws.iter_rows(values_only=True)
            h = None
            for r in rows:
                cells = [str(c or "") for c in r]
                if header_index(cells, "Frequency") is not None and header_index(cells, "Latitude", "Lat") is not None:
                    h = cells
                    break
            if not h:
                continue
            log(f"AU: {n} / {ws.title} headers: {h}")
            iF = header_index(h, "Frequency")
            iC = header_index(h, "Callsign", "Call sign")
            iA = header_index(h, "Area Served", "Area")
            iS = header_index(h, "State")
            iLa, iLo = header_index(h, "Latitude"), header_index(h, "Longitude")
            iP = header_index(h, "Maximum ERP", "ERP", "Power")
            iB = header_index(h, "Service", "Band", "Licence Type", "Purpose")
            iSt = header_index(h, "Status")
            iName = header_index(h, "Name", "Licensee")
            for r in rows:
                cells = ["" if c is None else str(c) for c in r]
                if len(cells) <= max(x for x in (iF, iLa, iLo) if x is not None):
                    continue
                if iSt is not None and cells[iSt] and not re.search(r"oper|lic|issued|current", cells[iSt], re.I):
                    continue
                f = num(cells[iF])
                kind = cells[iB].upper() if iB is not None else ""
                if "TV" in kind or "DIGITAL" in kind or "DAB" in kind:
                    continue
                band = "FM" if f > 30 else "AM"
                khz = f * 1000 if band == "FM" else f
                lat, lon = dms(cells[iLa]), dms(cells[iLo])
                if lat is None or lon is None:
                    continue
                if lat > 0:
                    lat = -lat  # Australia is south of the equator
                kw = num(cells[iP]) if iP is not None else 0
                kw = kw / 1000 if kw > 50 else kw  # ACMA lists watts
                l = line(band, khz, cells[iC] if iC is not None else "", cells[iName] if iName is not None else "",
                         cells[iA] if iA is not None else "", cells[iS] if iS is not None else "", lat, lon, kw)
                if l:
                    out.append(l)
    return out, "Australian Communications and Media Authority, Broadcast transmitter data (CC BY)"


# --------------------------------------------------------------------------- Switzerland
# BAKOM, Swiss radio and TV broadcasters (opendata.swiss / geo.admin.ch). Terms: open use, source
# must be given. Swiss grid coordinates (LV95 / LV03) are converted with swisstopo's formulas.

def swiss_to_wgs84(e, n):
    if e > 2_000_000:  # LV95
        e, n = e - 2_000_000, n - 1_000_000
    y, x = (e - 600_000) / 1e6, (n - 200_000) / 1e6
    lon = 2.6779094 + 4.728982 * y + 0.791484 * y * x + 0.1306 * y * x * x - 0.0436 * y ** 3
    lat = 16.9023892 + 3.238272 * x - 0.270978 * y * y - 0.002528 * x * x - 0.0447 * y * y * x - 0.0140 * x ** 3
    return lat * 100 / 36, lon * 100 / 36


def build_ch(log):
    items = json.loads(get("https://data.geo.admin.ch/api/stac/v0.9/collections/ch.bakom.radio-fernsehsender/items",
                           timeout=60))
    assets = [a for f in items.get("features", []) for a in f.get("assets", {}).values()]
    log(f"CH: assets {[(a.get('href'), a.get('type')) for a in assets]}")
    pick = (next((a for a in assets if re.search(r"\.csv(\.zip)?$", a.get("href", ""), re.I)), None)
            or next((a for a in assets if re.search(r"json", a.get("type", "") + a.get("href", ""), re.I)), None))
    if not pick:
        raise RuntimeError("no CSV or JSON asset")
    raw = get(pick["href"], timeout=300)
    if pick["href"].lower().endswith(".zip"):
        z = zipfile.ZipFile(io.BytesIO(raw))
        names = [n for n in z.namelist() if re.search(r"\.(csv|json|geojson)$", n, re.I)]
        log(f"CH: zip has {z.namelist()}")
        raw = z.read(names[0])
        href = names[0]
    else:
        href = pick["href"]
    rows = []
    if re.search(r"json", href, re.I):
        d = json.loads(raw)
        for ft in d.get("features", []):
            pr = dict(ft.get("properties") or {})
            c = (ft.get("geometry") or {}).get("coordinates") or []
            if len(c) >= 2:
                pr["_x"], pr["_y"] = c[0], c[1]
            rows.append(pr)
    else:
        table = read_csv_guess(raw)
        rows = [dict(zip(table[0], r)) for r in table[1:]]
    if not rows:
        raise RuntimeError("no rows")
    keys = list(rows[0].keys())
    log(f"CH: {len(rows)} rows; fields {keys}")
    for k in keys:
        if k != "description":
            log(f"CH:   {k}: {sorted({str(r.get(k))[:40] for r in rows})[:12]}")
    kF = keys[header_index(keys, "frequenz", "frequency", "frequence", "freq") or 0]
    kP = keys[header_index(keys, "programm", "program", "programme", "sender", "station", "name") or 0]
    kT = header_index(keys, "technologie", "technology", "typ", "type", "art", "dienst", "service")
    kE = header_index(keys, "_x", "e", "x", "ost", "est", "east", "lv95e", "koord_e", "longitude", "lon")
    kN = header_index(keys, "_y", "n", "y", "nord", "north", "lv95n", "koord_n", "latitude", "lat")
    kW = header_index(keys, "erp", "leistung", "power", "puissance")
    kS = header_index(keys, "standort", "site", "location", "ort", "lieu", "name")
    out = []
    for r in rows:
        # A site lists its services, programmes and frequencies side by side, comma-separated:
        # service "DAB+,RADIO,RADIO", programme "DIG I02,Radio X,SRF 1", freqchan "12A,97.7 MHz,101.2 MHz".
        svc = [x.strip() for x in str(r.get(keys[kT], "") if kT is not None else "").split(",")]
        prog = [x.strip() for x in str(r.get(kP, "")).split(",")]
        fq = [x.strip() for x in str(r.get(kF, "")).split(",")]
        try:
            ex, ny = float(r[keys[kE]]), float(r[keys[kN]])
        except (TypeError, ValueError, KeyError):
            continue
        lat, lon = (ny, ex) if abs(ex) < 180 and abs(ny) < 90 else swiss_to_wgs84(ex, ny)
        kw_txt = str(r.get(keys[kW], "")) if kW is not None else ""
        kw = num(re.sub(r"[^0-9.,]", "", kw_txt)) / (1000 if re.search(r"\bW\b", kw_txt) and "kW" not in kw_txt else 1)
        radio_progs = [p for k, p in zip(svc, prog) if k.upper() == "RADIO"] if len(svc) == len(prog) else prog
        mhz = [f for f in fq if "MHz" in f]
        for i, fx in enumerate(mhz):
            m = re.search(r"(\d{2,3}(?:[.,]\d{1,2})?)", fx)
            f = num(m.group(1)) if m else 0
            if not 87.5 <= f <= 108.0:
                continue
            name = clean(radio_progs[i] if i < len(radio_progs) else (radio_progs[0] if radio_progs else ""))
            if not name or name.startswith("???"):
                continue
            l = line("FM", f * 1000, name, name, str(r.get(keys[kS], "")).title() if kS is not None else "", "CH", lat, lon, kw)
            if l:
                out.append(l)
    return out, "BAKOM, Swiss radio and TV broadcasters (opendata.swiss, source: BAKOM)"


# --------------------------------------------------------------------------- Brazil
# Ministério das Comunicações, Conjunto de Dados de Radiodifusão (SCR), CSV. Dados abertos.

def read_csv_guess(raw):
    text = None
    for enc in ("utf-8-sig", "latin-1"):
        try:
            text = raw.decode(enc)
            break
        except UnicodeDecodeError:
            continue
    sample = text[:5000]
    delim = ";" if sample.count(";") > sample.count(",") else ","
    return list(csv.reader(io.StringIO(text), delimiter=delim))


def build_br(log):
    rows = read_csv_guess(get("https://s3.mcom.gov.br/radcom/SCR_DADOS_RADIODIFUSAO_TV_GTVD_RTV_RTVD_FM_OM.csv", timeout=300))
    h = rows[0]
    log(f"BR: {len(rows)} rows; headers: {h}")
    col = {name: i for i, name in enumerate(h)}

    def v(r, *names):
        for n in names:
            i = col.get(n)
            if i is not None and i < len(r) and r[i].strip():
                return r[i].strip()
        return ""

    def coord(r, *names):
        for n in names:
            x = num(v(r, n), 0.0)
            if x:
                return x
        return None

    seen, out = {}, []
    for r in rows[1:]:
        sv = v(r, "SiglaServico").upper()
        if sv not in ("FM", "OM", "RTR"):
            continue
        status = v(r, "Status_descricao")
        seen[(sv, status)] = seen.get((sv, status), 0) + 1
        if re.search(r"exclu|vag|cancel|extint|reserv|propost|dispon|aguardando dados|pendente", status, re.I):
            continue
        why = "kept"
        band = "AM" if sv == "OM" else "FM"
        f = num(v(r, "frequency", "licenca_frequency"))
        khz = f * 1000 if band == "FM" or f < 10 else f
        lat, lon = coord(r, "licenca_loctx_coordinates_1"), coord(r, "licenca_loctx_coordinates_0")
        if lat is None or lon is None:  # not yet licensed at a site: the planned location, else the town
            lat = coord(r, "srd_planobasico_MedLatitudeDecimal", "municipio_MedLatitudeDecimal")
            lon = coord(r, "srd_planobasico_MedLongitudeDecimal", "municipio_MedLongitudeDecimal")
        if lat is None or lon is None:
            seen[("skip", "no coordinates")] = seen.get(("skip", "no coordinates"), 0) + 1
            continue
        kw = num(v(r, "erp", "licenca_erp", "srd_planobasico_MedErpMax"))
        name = v(r, "licenca_entidade_NomeFantasia", "licensee", "srd_planobasico_NomeInteressada")
        call = v(r, "licenca_estacao_NomeIndicativo") or name
        l = line(band, khz, call, name, v(r, "NomeMunicipio", "srd_planobasico_NomeMunicipio"), v(r, "SiglaUF"),
                 lat, lon, kw)
        if l:
            out.append(l)
        else:
            why = f"rejected f={f} lat={lat} lon={lon}"
            if seen.get(("skip", "rejected"), 0) < 5:
                log(f"BR {why}")
            seen[("skip", "rejected")] = seen.get(("skip", "rejected"), 0) + 1
    log(f"BR: service/status counts {sorted(seen.items(), key=lambda x: -x[1])[:40]}; kept {len(out)}, unique {len(set(out))}")
    return out, "Ministério das Comunicações, Conjunto de Dados de Radiodifusão (dados abertos)"


# --------------------------------------------------------------------------- United States
# FCC AM Query and FM Query, the whole country (public domain). The radio used to ask the FCC live
# for its area; a weekly list lets US stations carry names, streams and types like everyone else's
# (the live FCC search stays as the fallback).

def fcc_line(line):
    """Same reading as lib/core/local_fcc.cpp parseFccLine: fields found by content."""
    f = [x.strip() for x in line.split("|")]
    if len(f) < 12:
        return None
    i = 0
    while i < len(f) and not f[i]:
        i += 1
    if i + 2 >= len(f):
        return None
    call = f[i]
    if not (3 <= len(call) <= 12) or not re.match(r"^[A-Za-z0-9()-]+$", call):
        return None
    m = re.match(r"^([0-9.]+)\s*(MHz|kHz)$", f[i + 1])
    if not m:
        return None
    band = "FM" if m.group(2) == "MHz" else "AM"
    khz = round(float(m.group(1)) * (1000 if band == "FM" else 1))
    r = {"call": call.replace("(FM)", "-FM"), "band": band, "khz": khz, "service": f[i + 2], "status": "",
         "city": "", "state": "", "hours": "", "kw": 0.0, "lat": None, "lon": None}
    k = i + 3
    while k < len(f):
        x = f[k]
        if not r["status"] and x in ("LIC", "CP", "APP", "STA", "CP MOD"):
            r["status"] = x
            if k + 2 < len(f) and re.match(r"^[A-Z]{2}$", f[k + 2]):
                r["city"], r["state"] = f[k + 1], f[k + 2]
        elif not r["hours"] and x in ("Daytime", "Nighttime", "Unlimited", "Critical Hours"):
            r["hours"] = x
        elif x.endswith("kW") and len(x) > 2:
            r["kw"] = max(r["kw"], num(x[:-2]))
        elif r["lat"] is None and x in ("N", "S") and k + 7 < len(f) and f[k + 4] in ("W", "E"):
            try:
                la = float(f[k + 1]) + float(f[k + 2]) / 60 + float(f[k + 3]) / 3600
                lo = float(f[k + 5]) + float(f[k + 6]) / 60 + float(f[k + 7]) / 3600
                r["lat"], r["lon"] = (-la if x == "S" else la), (-lo if f[k + 4] == "W" else lo)
                k += 7
            except ValueError:
                pass
        k += 1
    return r if r["lat"] is not None else None


def build_us(log):
    recs = []
    for url in ("https://transition.fcc.gov/fcc-bin/fmq?freq=88.1&fre2=107.9&list=4&size=9",
                "https://transition.fcc.gov/fcc-bin/amq?freq=530&fre2=1700&list=4&size=9"):
        text = get(url, timeout=600).decode("latin-1")
        got = [r for r in map(fcc_line, text.splitlines()) if r]
        log(f"US: {url.split('?')[0].rsplit('/', 1)[-1]}: {len(got)} records of {text.count(chr(10))} lines")
        recs += got
    # Licensed stations only, no boosters / backups / allotments; one line per station, its
    # strongest record, Daytime only if no record lets it stay on at night (as pickLocal does).
    best, night = {}, set()
    for r in recs:
        if r["status"] != "LIC" or r["service"] in ("FB", "FS", "FA"):
            continue
        key = (r["call"], r["khz"])
        if r["band"] == "FM" or r["hours"] in ("Nighttime", "Unlimited"):
            night.add(key)
        if key not in best or r["kw"] > best[key]["kw"]:
            best[key] = r
    out = []
    for key, r in best.items():
        l = line(r["band"], r["khz"], r["call"], "", r["city"].title(), r["state"], r["lat"], r["lon"], r["kw"],
                 "Unlimited" if key in night else "Daytime")
        if l:
            out.append(l)
    return out, "FCC AM Query and FM Query (public domain)"


# --------------------------------------------------------------------------- Wikidata (everywhere else)
# Community data, CC0. Fills in every country without a working regulator list above (never the US,
# which uses the FCC's live search). Location is the station's own, else its headquarters or city.

WD_STATIONS = """
SELECT ?item ?cc ?name ?f ?u ?c1 ?c3 ?call ?cityName WHERE {
  VALUES ?country { %COUNTRIES% }
  ?country wdt:P297 ?cc .
  ?item wdt:P17 ?country ; wdt:P31 wd:Q14350 ;
        p:P2144/psv:P2144 [ wikibase:quantityAmount ?f ; wikibase:quantityUnit ?u ] .
  VALUES ?u { wd:Q732707 wd:Q3194304 }
  OPTIONAL { ?item wdt:P625 ?c1 }
  OPTIONAL { ?item wdt:P131 ?city . ?city wdt:P625 ?c3 . OPTIONAL { ?city rdfs:label ?cityName FILTER(LANG(?cityName) = "en") } }
  OPTIONAL { ?item rdfs:label ?name }
  OPTIONAL { ?item wdt:P2317 ?call }
  MINUS { ?item wdt:P576 ?ended }
}
"""
WD_ALL_COUNTRIES = """
SELECT DISTINCT ?country ?cc WHERE { ?country wdt:P297 ?cc ; wdt:P31/wdt:P279* wd:Q6256 . MINUS { ?country wdt:P576 ?e } }
"""
POINT = re.compile(r"Point\(([-0-9.eE]+) ([-0-9.eE]+)\)")


def wd_query(q, tries=2):
    url = "https://query.wikidata.org/sparql?format=json&query=" + urllib.parse.quote(q)
    return json.loads(get(url, timeout=180, tries=tries))["results"]["bindings"]


def wd_batch(qids):
    """Stations of several countries in one query: {cc: set(lines)}."""
    url = "https://query.wikidata.org/sparql?format=json&query=" + urllib.parse.quote(
        WD_STATIONS.replace("%COUNTRIES%", " ".join("wd:" + q for q in qids)))
    rows = json.loads(get(url, timeout=75, tries=1))["results"]["bindings"]
    # Rows repeat per label/city; keep one per station and frequency, preferring an English name.
    best = {}
    for b in rows:
        key = (b["item"]["value"], b["f"]["value"], b["u"]["value"], b["cc"]["value"].upper())
        nm = b.get("name", {})
        rank = 0 if nm.get("xml:lang") == "en" else 1 if nm.get("xml:lang") == "mul" else 2 if nm else 3
        if b.get("c1"):
            rank -= 0.5
        if key not in best or rank < best[key][0]:
            best[key] = (rank, b)
    out = {}
    for (_item, fval, unit, cc), (_r, b) in best.items():
        hz = float(fval) * (1e6 if unit.endswith("Q732707") else 1e3)  # MHz or kHz
        m = POINT.search(b.get("c1", b.get("c3", {})).get("value", ""))
        if not m:
            continue
        name = b.get("name", {}).get("value", "")
        call = b.get("call", {}).get("value", "") or name
        if not call:
            continue
        l = line("AM" if hz < 2e6 else "FM", hz / 1000, call, name, b.get("cityName", {}).get("value", ""), cc,
                 float(m.group(2)), float(m.group(1)), 0)
        if l:
            out.setdefault(cc, set()).add(l)
    return out


def build_wikidata(log, outdir="out"):
    """Every country's Wikidata stations, one small query each (batches time out on the public
    service). Answers are kept on the data branch (w/<CC>.txt, w/index.json) and the stalest
    countries are asked again first, within a time budget, so a slow week only delays some
    refreshes and never loses data. Returns ({cc: lines}, set of countries with nothing at all)."""
    import os
    wdir = os.path.join(outdir, "w")
    os.makedirs(wdir, exist_ok=True)
    try:
        seen = json.load(open(os.path.join(wdir, "index.json")))
    except Exception:  # noqa: BLE001
        seen = {}
    countries = {}
    for b in wd_query(WD_ALL_COUNTRIES, 3):
        cc = b["cc"]["value"].upper()
        if re.match(r"^[A-Z]{2}$", cc):
            countries[b["country"]["value"].rsplit("/", 1)[-1]] = cc
    # Countries with an official list need Wikidata only for station names, and the most people
    # are there: ask them first, then the rest, never-asked / oldest first.
    first = ("US", "CA", "BR", "CH", "GB", "AU")
    order = sorted(countries.items(), key=lambda x: (x[1] not in first or seen.get(x[1], 0) > time.time() - 6 * 86400,
                                                     seen.get(x[1], 0), x[1]))
    deadline, asked, failed = time.time() + 20 * 60, 0, []
    for q, cc in order:
        if time.time() > deadline:
            break
        try:
            got = wd_batch([q]).get(cc, set())
            with open(os.path.join(wdir, f"{cc}.txt"), "w", encoding="utf-8") as fh:
                fh.write("".join(l + "\n" for l in sorted(got)))
            seen[cc] = int(time.time())
            asked += 1
        except Exception as ex:  # noqa: BLE001
            failed.append(cc)
            log(f"Wikidata {cc}: FAILED {ex}")
        time.sleep(0.5)
    with open(os.path.join(wdir, "index.json"), "w") as fh:
        json.dump(seen, fh, indent=0, sort_keys=True)
    per, missing = {}, set()
    for cc in countries.values():
        try:
            lines = {l.rstrip("\n") for l in open(os.path.join(wdir, f"{cc}.txt"), encoding="utf-8") if l.strip()}
            if lines:
                per[cc] = lines
        except OSError:
            missing.add(cc)
    log(f"Wikidata: asked {asked} countries this week (stalest first), {len(failed)} failed; "
        f"{sum(len(v) for v in per.values())} stations in {len(per)} countries on hand; never answered yet: {len(missing)}")
    return per, missing


# --------------------------------------------------------------------------- names and streams

STOP = set("""radio fm am the station stereo hd live official online mhz khz de la el le les del da do das dos di du
der die das und and et y e of en a ltda ltd sa s eireli me inc llc gmbh co corp fundacao fundacion sociedade sistema
empresa comunicacao comunicacoes comunicaciones radiodifusao radiodifusora emissora broadcasting network""".split())


def tokens(s):
    s = strip_accents(str(s)).lower().replace("&", " and ")
    return [t for t in re.findall(r"[a-z0-9]+", s) if t not in STOP]


def fields(l):
    f = l.split("|")
    return f + [""] * (12 - len(f))


def call_key(c):
    c = strip_accents(c).upper()
    c = re.sub(r"[-\s]*(FM|AM|TV)$", "", c)
    return re.sub(r"[^A-Z0-9]", "", c)


def merge_names(lines, wd_lines, log, cc):
    """Official lists often carry only call signs (Canada) or licensee companies (Brazil): take the
    station's name from Wikidata, matched by call sign, else same frequency within 50 km."""
    by_call, by_freq = {}, {}
    for w in wd_lines:
        f = fields(w)
        if f[3] and call_key(f[2]) and call_key(f[2]) != call_key(f[3]):
            by_call.setdefault((f[0], call_key(f[2])), f[3])  # WXYZ (AM) and WXYZ-FM are different stations
        if f[3]:
            by_freq.setdefault((f[0], f[1]), []).append((float(f[6]), float(f[7]), f[3]))
    out, named = [], 0
    for l in lines:
        f = fields(l)[:10]
        name = by_call.get((f[0], call_key(f[2])))
        if not name:
            la, lo = float(f[6]), float(f[7])
            near = [n for (wla, wlo, n) in by_freq.get((f[0], f[1]), []) if km(la, lo, wla, wlo) < 50]
            name = near[0] if len(near) == 1 else None
        if name and name != f[3]:
            f[3] = clean(name)
            named += 1
        out.append("|".join(f))
    log(f"{cc}: {named} of {len(lines)} stations named from Wikidata")
    return out


def km(a, b, c, d):
    p = math.pi / 180
    h = math.sin((c - a) * p / 2) ** 2 + math.cos(a * p) * math.cos(c * p) * math.sin((d - b) * p / 2) ** 2
    return 12742 * math.asin(math.sqrt(min(1, h)))


# Station types for the app's filter, from the stream's Radio Browser tags and the station's name.
TYPES = {
    "news": ["news", "noticias", "nachrichten", "informacion", "information", "actualites", "notizie"],
    "talk": ["talk", "talk radio", "news talk", "news/talk", "politics", "public affairs", "discussion", "call-in"],
    "sports": ["sport", "sports", "espn", "deportes", "football", "baseball", "soccer", "futbol"],
    "public": ["public radio", "npr", "public", "pbs", "bbc", "cbc", "radio-canada", "ard", "abc australia", "rai",
               "rne", "nhk", "pacifica", "public broadcasting"],
    "college": ["college", "university", "campus", "student", "universitaria", "universidad"],
    "religious": ["christian", "gospel", "religious", "religion", "catholic", "worship", "church", "praise",
                  "evangelical", "islamic", "quran", "bible", "ccm", "christian contemporary", "sermons"],
    "country": ["country", "bluegrass", "americana", "country music"],
    "rock": ["rock", "classic rock", "alternative", "metal", "indie", "punk", "hard rock", "alternative rock"],
    "pop": ["pop", "top 40", "top40", "hits", "chr", "adult contemporary", "hot ac", "contemporary hits"],
    "hiphop": ["hip hop", "hip-hop", "hiphop", "rap", "urban", "rnb", "r&b", "soul", "urban contemporary"],
    "jazz": ["jazz", "blues", "smooth jazz"],
    "classical": ["classical", "opera", "klassik", "baroque", "classical music", "musica clasica"],
    "oldies": ["oldies", "classic hits", "60s", "70s", "80s", "90s", "retro", "golden oldies"],
    "dance": ["dance", "electronic", "edm", "house", "techno", "club"],
    "latin": ["latin", "latino", "spanish", "regional mexican", "tejano", "salsa", "reggaeton", "espanol", "mexican",
              "banda", "musica latina"],
    "kids": ["kids", "children", "family", "childrens"],
    "community": ["community", "community radio"],
}
NAME_HINTS = {"news": ["news"], "talk": ["talk"], "sports": ["sports", "espn", "sport"], "public": ["npr", "public radio"],
              "religious": ["gospel", "christian", "catholic", "praise", "faith", "salem"], "country": ["country"],
              "jazz": ["jazz"], "classical": ["classical"], "oldies": ["oldies"], "latin": ["latino", "la ley", "tejano"],
              "college": ["university", "college"]}
TAG_TO_TYPE = {t: k for k, ts in TYPES.items() for t in ts}


def station_types(rb_tags, name):
    found = set()
    for t in (x.strip().lower() for x in (rb_tags or "").split(",")):
        if t in TAG_TO_TYPE:
            found.add(TAG_TO_TYPE[t])
    low = " " + strip_accents(name or "").lower() + " "
    for k, hints in NAME_HINTS.items():
        if any(re.search(r"\b" + re.escape(h) + r"\b", low) for h in hints):
            found.add(k)
    return ",".join(sorted(found)[:4])


_RB = None
_RB_DEADLINE = [0.0]  # Radio Browser gets a time budget; past it, last week's stream ids are kept


def radio_browser(log):
    """The whole Radio Browser directory, in pages of 10,000 (one huge request gets a 502 from
    their proxy), grouped by country. Tries each mirror in turn."""
    global _RB
    if _RB is None:
        _RB = False
        for host in ("de1", "nl1"):
            try:
                allst, offset = [], 0
                while True:
                    t0 = time.time()
                    page = json.loads(get(f"https://{host}.api.radio-browser.info/json/stations?hidebroken=false"
                                          f"&order=stationuuid&limit=10000&offset={offset}", timeout=90, tries=1))
                    log(f"Radio Browser ({host}): page at {offset}: {len(page)} in {time.time() - t0:.0f} s")
                    allst += page
                    offset += len(page)
                    if len(page) < 10000:
                        break
                groups = {}
                for r in allst:
                    groups.setdefault((r.get("countrycode") or "").upper(), []).append(r)
                _RB = groups
                log(f"Radio Browser ({host}): {len(allst)} streams in {len(groups)} countries, {offset // 10000 + 1} pages")
                break
            except Exception as ex:  # noqa: BLE001
                log(f"Radio Browser ({host}): {ex}")
    return _RB


def rb_countries(log):
    """Country codes Radio Browser has streams for."""
    directory = radio_browser(log)
    if directory:
        return sorted(directory)
    for host in ("de1", "de2", "fi1", "at1"):
        try:
            return sorted({(c.get("iso_3166_1") or "").upper() for c in
                           json.loads(get(f"https://{host}.api.radio-browser.info/json/countries", timeout=60, tries=1))
                           if (c.get("stationcount") or 0) >= 3})
        except Exception as ex:  # noqa: BLE001
            log(f"Radio Browser countries ({host}): {ex}")
    return []


def radio_browser_country(cc, log):
    directory = radio_browser(log)
    if directory:
        return directory.get(cc, [])
    if cc in _RB_CC:
        return _RB_CC[cc]
    if not _RB_DEADLINE[0]:
        _RB_DEADLINE[0] = time.time() + 15 * 60
    if time.time() > _RB_DEADLINE[0]:
        log(f"{cc}: Radio Browser time budget used up; keeping last week's streams")
        return None
    got = None
    for host in ("de1", "nl1"):  # the directory has several mirrors
        try:
            got = json.loads(get(f"https://{host}.api.radio-browser.info/json/stations/bycountrycodeexact/{cc}"
                                 "?hidebroken=false&limit=100000", timeout=60, tries=1))
            break
        except Exception as ex:  # noqa: BLE001
            log(f"{cc}: Radio Browser {host}: {ex}")
    _RB_CC[cc] = got
    return got


_ST = """AL alabama|AK alaska|AZ arizona|AR arkansas|CA california|CO colorado|CT connecticut|DE delaware|
DC district of columbia|FL florida|GA georgia|HI hawaii|ID idaho|IL illinois|IN indiana|IA iowa|KS kansas|KY kentucky|
LA louisiana|ME maine|MD maryland|MA massachusetts|MI michigan|MN minnesota|MS mississippi|MO missouri|MT montana|
NE nebraska|NV nevada|NH new hampshire|NJ new jersey|NM new mexico|NY new york|NC north carolina|ND north dakota|
OH ohio|OK oklahoma|OR oregon|PA pennsylvania|RI rhode island|SC south carolina|SD south dakota|TN tennessee|TX texas|
UT utah|VT vermont|VA virginia|WA washington|WV west virginia|WI wisconsin|WY wyoming|PR puerto rico|GU guam|
VI virgin islands|AB alberta|BC british columbia|MB manitoba|NB new brunswick|NL newfoundland and labrador|
NS nova scotia|NT northwest territories|NU nunavut|ON ontario|PE prince edward island|QC quebec|SK saskatchewan|YT yukon"""
REGION_BY_NAME = {"newfoundland": "NL"}
for _x in _ST.replace("\n", "").split("|"):
    _code, _name = _x.split(" ", 1)
    REGION_BY_NAME[_name] = _code
    REGION_BY_NAME[_code.lower()] = _code


def region_code(s):
    s = strip_accents(str(s or "")).strip().lower()
    return REGION_BY_NAME.get(s, "")


FREQ_RE = re.compile(r"(?<![0-9.,])(8[7-9]|9[0-9]|10[0-8])[.,]([0-9])(?![0-9])|(?<![0-9.,])(5[3-9][0-9]|[6-9][0-9]{2}|1[0-6][0-9]{2}|1700)\s*(?:am\b|khz\b|kHz\b)", re.I)


def freqs_in(text):
    """Frequencies written in a stream's name or tags: ("FM", 101300) for "101.3", ("AM", 1010) for "1010 AM"."""
    out = set()
    for m in FREQ_RE.finditer(text):
        if m.group(1):
            out.add(("FM", int(m.group(1)) * 1000 + int(m.group(2)) * 100))
        else:
            out.add(("AM", int(m.group(3))))
    return out


def home_label(url):
    m = re.match(r"^(?:https?://)?(?:www\.)?([^/:?#]+)", str(url or "").strip().lower())
    if not m:
        return ""
    parts = m.group(1).split(".")
    return parts[-2] if len(parts) >= 2 else parts[0]


def rb_index(rb):
    idx, idx_f, info = {}, {}, []
    for i, r in enumerate(rb):
        toks = set(tokens(r.get("name", "")))
        tag_toks = set(tokens(r.get("tags", "")))
        try:
            g = (float(r["geo_lat"]), float(r["geo_long"])) if r.get("geo_lat") not in (None, "") else None
        except (TypeError, ValueError):
            g = None
        text = r.get("name", "") + " " + r.get("tags", "")
        home = home_label(r.get("homepage"))
        fq = freqs_in(text)
        info.append({"toks": toks, "all": toks | tag_toks | set(tokens(home)), "g": g, "fq": fq, "home": home,
                     "region": region_code(r.get("state")), "r": r})
        for t in toks | tag_toks | ({home} if home else set()):
            idx.setdefault(t, []).append(i)
        for q in fq:
            idx_f.setdefault(q, []).append(i)
    return idx, idx_f, info


_RB_CC = {}


def match_streams(lines, cc, log):
    """Radio Browser's streams for the country, matched to each station by call sign (in the name,
    tags or website address), name, frequency, state/province, town and position; the stream's id
    goes in the 11th field. The radio checks the streams itself, so this only has to find them."""
    rb = radio_browser_country(cc, log)
    if rb is None:
        out = []
        for l in lines:
            f = fields(l)[:10]
            types = station_types("", f[3] or f[2])
            out.append("|".join(f + (["", types] if types else [])))
        return out
    _RB_CC[cc] = rb
    idx, idx_f, info = rb_index(rb)
    out, matched = [], 0
    for l in lines:
        f = fields(l)[:10]
        name_toks = set(tokens(f[3]))
        city_toks = set(tokens(f[4]))
        ck = call_key(f[2]).lower()
        call_ok = len(ck) >= 3 and not ck.isdigit()
        cands = set()
        for t in name_toks | ({ck} if call_ok else set()):
            if len(idx.get(t, [])) < 400:  # skip words every station has
                cands.update(idx.get(t, []))
        band, khz = f[0], int(f[1])
        cands.update(idx_f.get((band, khz), []))
        la, lo = float(f[6]), float(f[7])
        region = f[5].upper() if len(f[5]) == 2 else ""
        best, best_score = None, 0
        for i in cands:
            x = info[i]
            r, toks = x["r"], x["toks"]
            sc = 0.0
            if call_ok and (ck in x["all"] or (x["home"].startswith(ck) and len(ck) >= 4)):
                sc += 3
            if name_toks and toks == name_toks:
                sc += 4
            elif name_toks and name_toks <= toks:
                sc += 2.5
            elif name_toks and len(name_toks & toks) >= max(2, len(name_toks) - 1):
                sc += 1.5
            if (band, khz) in x["fq"]:
                sc += 1.5
            if region and x["region"]:
                sc += 1 if x["region"] == region else -1.5
            if city_toks and city_toks <= x["all"]:
                sc += 1
            if x["g"]:
                d = km(la, lo, x["g"][0], x["g"][1])
                sc += 1 if d < 100 else -2 if d > 300 else 0
            if r.get("lastcheckok") == 1:
                sc += 0.5
            sc += min(r.get("clickcount", 0) or 0, 1000) / 10000
            if sc > best_score:
                best, best_score = r, sc
        rb_id, rb_tags = "", ""
        if best is not None and best_score >= 3:
            rb_id, rb_tags = best["stationuuid"], best.get("tags", "")
            matched += 1
        types = station_types(rb_tags, f[3] or f[2])
        if rb_id or types:
            f.append(rb_id)
        if types:
            f.append(types)
        out.append("|".join(f))
    log(f"{cc}: streams found for {matched} of {len(lines)} stations ({len(rb)} streams listed for {cc})")
    return out


def rb_estimated(lines, cc, log):
    """Where there's no official list: streams whose name or tags give a frequency and whose
    directory entry has a position become estimated stations (unless a listed station already
    has that frequency within 50 km)."""
    rb = _RB_CC.get(cc) or radio_browser_country(cc, log) or []
    have = {}
    for l in lines:
        f = fields(l)
        have.setdefault((f[0], f[1]), []).append((float(f[6]), float(f[7])))
    out, added = list(lines), 0
    seen = set()
    for r in rb:
        try:
            g = (float(r["geo_lat"]), float(r["geo_long"])) if r.get("geo_lat") not in (None, "") else None
        except (TypeError, ValueError):
            g = None
        if not g or (abs(g[0]) < 1e-6 and abs(g[1]) < 1e-6):
            continue
        fq = freqs_in(r.get("name", "") + " " + r.get("tags", ""))
        if len(fq) != 1:  # none, or several (a network listing all its frequencies): can't tell
            continue
        band, khz = next(iter(fq))
        if any(km(g[0], g[1], a, b) < 50 for (a, b) in have.get((band, str(khz)), [])):
            continue
        key = (band, khz, round(g[0], 1), round(g[1], 1))
        if key in seen:
            continue
        seen.add(key)
        name = re.sub(r"\s+", " ", r.get("name", "")).strip()[:60]
        l = line(band, khz, name, name, "", cc, g[0], g[1], 0)
        if not l:
            continue
        types = station_types(r.get("tags", ""), name)
        out.append(l + "|" + r["stationuuid"] + ("|" + types if types else ""))
        have.setdefault((band, str(khz)), []).append(g)
        added += 1
    if added:
        log(f"{cc}: {added} estimated stations from Radio Browser (frequency in the name, directory position)")
    return out


def carry_over(lines, old_path, cc, log):
    """A station that got no stream id this week (Radio Browser down, or a weaker match) keeps
    last week's id and types, so one bad week doesn't strip the streams off a list."""
    try:
        old = {}
        for l in open(old_path, encoding="utf-8"):
            f = fields(l.rstrip("\n"))
            if f[10] or f[11] or f[3]:
                old[(f[0], f[1], f[2])] = (f[10], f[11], f[3])
    except OSError:
        return lines
    out, kept = [], 0
    for l in lines:
        f = fields(l)
        prev = old.get((f[0], f[1], f[2]))
        if prev and not f[3] and prev[2]:
            f[3] = prev[2]  # a name from last week (Wikidata down this week)
        if prev and not f[10] and prev[0]:
            f[10], f[11] = prev[0], f[11] or prev[1]
            kept += 1
        out.append("|".join(f[:12] if f[11] else f[:11] if f[10] else f[:10]))  # noqa: E501
    if kept:
        log(f"{cc}: kept last week's stream for {kept} stations")
    return out


# ---------------------------------------------------------------------------

BUILDERS = {"US": build_us, "GB": build_gb, "CA": build_ca, "AU": build_au, "BR": build_br, "CH": build_ch}


TILE_DEG = 2     # a tile is 2° × 2° (about 220 × 150 km in mid latitudes)
BLOCK_DEG = 10   # tiles are indexed by 10° block, so a radio reads one or two small indexes


def cfile(outdir, cc):
    """A country's merged list (kept on the branch for next week's build, not read by radios)."""
    import os
    p = os.path.join(outdir, "c", f"{cc}.txt")
    return p if os.path.exists(p) or not os.path.exists(os.path.join(outdir, f"{cc}.txt")) else \
        os.path.join(outdir, f"{cc}.txt")  # older layout


def write_tiles(outdir, index, log):
    """Every station into its 2° tile (t/<lat>_<lon>.txt, south-west corner), and per 10° block an
    index of its tiles' sizes and SHA-256 plus the sources they draw on (t/<lat>_<lon>.json)."""
    import hashlib
    import os
    import shutil
    tdir = os.path.join(outdir, "t")
    shutil.rmtree(tdir, ignore_errors=True)  # last week's tiles never linger
    os.makedirs(tdir)
    tiles = {}
    for cc in index["countries"]:
        for l in open(cfile(outdir, cc), encoding="utf-8"):
            l = l.rstrip("\n")
            if not l:
                continue
            f = fields(l)
            la, lo = float(f[6]), float(f[7])
            key = (math.floor(la / TILE_DEG) * TILE_DEG, math.floor(lo / TILE_DEG) * TILE_DEG)
            tiles.setdefault(key, {"lines": [], "cc": set()})
            tiles[key]["lines"].append(l)
            tiles[key]["cc"].add(cc)
    blocks = {}
    for (la, lo), t in tiles.items():
        data = ("\n".join(sorted(t["lines"])) + "\n").encode("utf-8")
        with open(os.path.join(tdir, f"{la}_{lo}.txt"), "wb") as fh:
            fh.write(data)
        b = (math.floor(la / BLOCK_DEG) * BLOCK_DEG, math.floor(lo / BLOCK_DEG) * BLOCK_DEG)
        blk = blocks.setdefault(b, {"tiles": {}, "sources": {}})
        blk["tiles"][f"{la}_{lo}"] = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(), "n": len(t["lines"])}
        for cc in t["cc"]:
            blk["sources"][cc] = index["countries"][cc]["source"]
    for (la, lo), blk in blocks.items():
        with open(os.path.join(tdir, f"{la}_{lo}.json"), "w") as fh:
            json.dump(blk, fh, separators=(",", ":"))
    sizes = sorted(len(open(os.path.join(tdir, f"{a}_{b}.txt"), "rb").read()) for (a, b) in tiles)
    log(f"Tiles: {len(tiles)} tiles in {len(blocks)} blocks; largest {sizes[-1] if sizes else 0} bytes, "
        f"median {sizes[len(sizes) // 2] if sizes else 0}")
    index["tiles"] = {"deg": TILE_DEG, "block": BLOCK_DEG, "count": len(tiles)}


def main():
    import hashlib
    import os
    outdir = sys.argv[1] if len(sys.argv) > 1 else "out"
    only = set(sys.argv[2:])
    os.makedirs(outdir, exist_ok=True)
    index = {"updated": int(time.time()), "format": "band|khz|call|name|city|region|lat|lon|kw|hours|stream|types",
             "countries": {}}
    old = {}
    try:
        old = json.load(open(os.path.join(outdir, "index.json")))["countries"]
    except Exception:  # noqa: BLE001
        pass
    failed = []
    if only:  # a partial rebuild keeps every list it isn't rebuilding
        for cc, meta in old.items():
            rebuilding = cc in only or (meta.get("community") and "WD" in only)
            if not rebuilding and os.path.exists(cfile(outdir, cc)):
                index["countries"][cc] = meta

    official = {}
    for cc, fn in BUILDERS.items():
        if only and cc not in only:
            continue
        try:
            lines, source = fn(print)
            lines = sorted(set(lines))
            if len(lines) < 20:
                raise RuntimeError(f"only {len(lines)} stations — the source format probably changed")
            official[cc] = (lines, source)
            print(f"{cc}: {len(lines)} stations; first: {lines[:3]}", flush=True)
        except Exception as ex:  # noqa: BLE001
            failed.append(cc)
            print(f"{cc}: FAILED: {type(ex).__name__}: {ex}", flush=True)
            if cc in old and os.path.exists(cfile(outdir, cc)) and not old[cc].get("community"):
                index["countries"][cc] = old[cc]  # keep last week's list

    wd, wd_missing = {}, set()
    if not only or "WD" in only or official:
        try:
            wd, wd_missing = build_wikidata(print, outdir)
        except Exception as ex:  # noqa: BLE001
            failed.append("WD")
            wd_missing = {"*"}
            print(f"Wikidata: FAILED: {type(ex).__name__}: {ex}", flush=True)
    # A country Wikidata couldn't answer for this week keeps last week's community list as its base.
    for cc, meta in old.items():
        if meta.get("community") and (cc in wd_missing or "*" in wd_missing) and cc not in wd:
            try:
                wd[cc] = {fields(l.rstrip("\n"))[:10] and "|".join(fields(l.rstrip("\n"))[:10])
                          for l in open(cfile(outdir, cc), encoding="utf-8") if l.strip()}
                print(f"{cc}: Wikidata unavailable, last week's {len(wd[cc])} stations kept", flush=True)
            except OSError:
                pass

    final = {}
    for cc, (lines, source) in official.items():
        final[cc] = (merge_names(lines, wd.get(cc, ()), print, cc), {"source": source})
    if not only or "WD" in only:
        for cc, lines in wd.items():
            if cc == "US" or cc in final or cc in index["countries"] and not index["countries"][cc].get("community"):
                continue  # an official list (this week's or last week's) wins
            final[cc] = (sorted(lines), {"source": "Wikidata (CC0) and Radio Browser, community-maintained",
                                         "community": True})
        if "WD" in failed:
            for cc, meta in old.items():
                if meta.get("community") and cc not in index["countries"] and cc not in final:
                    index["countries"][cc] = meta

    # Countries with no list at all still get Radio Browser's estimated stations below.
    if (not only or "WD" in only) and radio_browser(print):  # only with the whole directory in hand
        for cc in rb_countries(print):
            if re.match(r"^[A-Z]{2}$", cc) and cc != "US" and cc not in final and \
                    not (cc in index["countries"] and not index["countries"][cc].get("community")):
                final[cc] = ([], {"source": "Radio Browser (estimated), community-maintained", "community": True})
    for cc, (lines, meta) in sorted(final.items()):
        lines = match_streams(lines, cc, print)
        if meta.get("community"):
            lines = rb_estimated(lines, cc, print)
        if len(lines) < 3:
            continue
        lines = carry_over(lines, cfile(outdir, cc), cc, print)
        os.makedirs(os.path.join(outdir, "c"), exist_ok=True)
        with open(os.path.join(outdir, "c", f"{cc}.txt"), "w", encoding="utf-8") as f:
            f.write("\n".join(sorted(lines)) + "\n")
        streams = sum(1 for l in lines if l.count("|") >= 10 and fields(l)[10])
        index["countries"][cc] = {"count": len(lines), "streams": streams, "updated": index["updated"], **meta}

    # Lists kept from last week in the older layout move under c/.
    for cc in index["countries"]:
        src = cfile(outdir, cc)
        dst = os.path.join(outdir, "c", f"{cc}.txt")
        if src != dst:
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            os.replace(src, dst)
    index["countries"] = {cc: {k: v for k, v in m.items() if k not in ("bytes", "sha256")}
                          for cc, m in index["countries"].items()}
    write_tiles(outdir, index, print)
    with open(os.path.join(outdir, "index.json"), "w") as f:
        json.dump(index, f, indent=1)
    print("failed:", failed or "none")


if __name__ == "__main__":
    main()
