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
import urllib.request
import zipfile

UA = "PhilcoRadio-station-lists/1.0 (+https://github.com/sagron/philco-radio)"


def get(url, timeout=120):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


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
    page = "https://www.acma.gov.au/list-transmitters-licence-broadcast"
    zips = [u for u in links(page, r"BroadcastTransmitterExcel.*\.zip")]
    log(f"AU: {zips}")
    z = zipfile.ZipFile(io.BytesIO(get(zips[0])))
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
    for r in rows[1:3]:
        log(f"BR sample: {r}")
    iSv = header_index(h, "Servico", "Serviço", "Tipo Servico")
    iF = header_index(h, "Frequencia", "Frequência", "Canal")
    iLa, iLo = header_index(h, "Latitude"), header_index(h, "Longitude")
    iCity, iUF = header_index(h, "Municipio", "Município"), header_index(h, "UF")
    iName = header_index(h, "Nome Fantasia", "Entidade", "Razao Social")
    iCall = header_index(h, "Indicativo", "Prefixo")
    iP = header_index(h, "ERP", "Potencia", "Potência")
    iSt = header_index(h, "Situacao", "Situação", "Status")
    out = []
    for r in rows[1:]:
        if len(r) < len(h) // 2:
            continue
        sv = r[iSv].upper() if iSv is not None else ""
        if sv not in ("FM", "OM", "RTR", "RTRFM"):
            continue
        if iSt is not None and r[iSt] and re.search(r"vago|vaga|cancel|extint", r[iSt], re.I):
            continue
        band = "AM" if sv == "OM" else "FM"
        f = num(r[iF])
        khz = f * 1000 if band == "FM" and f < 200 else f
        lat, lon = dms(r[iLa]), dms(r[iLo])
        if lat is None or lon is None:
            continue
        kw = num(r[iP]) if iP is not None else 0
        name = r[iName] if iName is not None else ""
        l = line(band, khz, r[iCall] if iCall is not None and r[iCall] else name, name,
                 (r[iCity] if iCity is not None else "").title(), r[iUF] if iUF is not None else "", lat, lon, kw)
        if l:
            out.append(l)
    return out, "Ministério das Comunicações, Conjunto de Dados de Radiodifusão (dados abertos)"


# ---------------------------------------------------------------------------

BUILDERS = {"GB": build_gb, "CA": build_ca, "AU": build_au, "BR": build_br}


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else "out"
    only = set(sys.argv[2:])
    import os
    os.makedirs(outdir, exist_ok=True)
    index = {"updated": int(time.time()), "format": "band|khz|call|name|city|region|lat|lon|kw|hours", "countries": {}}
    old = {}
    try:
        old = json.load(open(os.path.join(outdir, "index.json")))["countries"]
    except Exception:  # noqa: BLE001
        pass
    failed = []
    for cc, fn in BUILDERS.items():
        if only and cc not in only:
            continue
        logs = []
        log = lambda m, cc=cc: (logs.append(m), print(m, flush=True))  # noqa: E731
        try:
            lines, source = fn(log)
            lines = sorted(set(lines))
            if len(lines) < 20:
                raise RuntimeError(f"only {len(lines)} stations — the source format probably changed")
            with open(os.path.join(outdir, f"{cc}.txt"), "w", encoding="utf-8") as f:
                f.write("\n".join(lines) + "\n")
            index["countries"][cc] = {"count": len(lines), "source": source, "updated": index["updated"]}
            print(f"{cc}: {len(lines)} stations; first: {lines[:3]}", flush=True)
        except Exception as ex:  # noqa: BLE001
            failed.append(cc)
            print(f"{cc}: FAILED: {type(ex).__name__}: {ex}", flush=True)
            if cc in old and os.path.exists(os.path.join(outdir, f"{cc}.txt")):
                index["countries"][cc] = old[cc]  # keep last week's list
    with open(os.path.join(outdir, "index.json"), "w") as f:
        json.dump(index, f, indent=1)
    print("failed:", failed or "none")


if __name__ == "__main__":
    main()
