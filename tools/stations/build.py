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

UA = "PhilcoRadio-station-lists/1.0 (+https://github.com/sagron/philco-radio)"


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
    page = "https://www.acma.gov.au/list-transmitters-licence-broadcast"
    zips = links(page, r"BroadcastTransmitterExcel.*\.zip")
    log(f"AU: {zips}")
    z = zipfile.ZipFile(io.BytesIO(get(zips[0], timeout=600)))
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


# --------------------------------------------------------------------------- Wikidata (everywhere else)
# Community data, CC0. Fills in every country without a working regulator list above (never the US,
# which uses the FCC's live search). Location is the station's own, else its headquarters or city.

WD_STATIONS = """
SELECT ?item ?name ?cc ?f ?u ?c1 ?c3 ?call ?cityName WHERE {
  %SCOPE%
  ?country wdt:P297 ?cc .
  FILTER(?country != wd:Q30)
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
WD_COUNTRIES = """
SELECT DISTINCT ?country WHERE { VALUES ?continent { %CONTINENT% } ?country wdt:P30 ?continent ; wdt:P297 ?cc . }
"""
# Africa, Asia, Europe, North America, South America, Oceania (both of Wikidata's items for it)
WD_CONTINENTS = ["wd:Q15", "wd:Q48", "wd:Q46", "wd:Q49", "wd:Q18", "wd:Q538 wd:Q55643"]
POINT = re.compile(r"Point\(([-0-9.eE]+) ([-0-9.eE]+)\)")


def wd_query(q, tries=2):
    url = "https://query.wikidata.org/sparql?format=json&query=" + urllib.parse.quote(q)
    return json.loads(get(url, timeout=180, tries=tries))["results"]["bindings"]


def build_wikidata(log, skip):
    rows = []
    for cont in WD_CONTINENTS:
        # A whole continent in one query when the service manages it, else country by country.
        try:
            part = wd_query(WD_STATIONS.replace("%SCOPE%", f"VALUES ?continent {{ {cont} }} ?country wdt:P30 ?continent ."), 1)
            log(f"Wikidata {cont}: {len(part)} rows")
            rows += part
            time.sleep(3)
            continue
        except Exception as ex:  # noqa: BLE001
            log(f"Wikidata {cont}: {ex}; going country by country")
        try:
            countries = [b["country"]["value"].rsplit("/", 1)[-1] for b in wd_query(WD_COUNTRIES.replace("%CONTINENT%", cont))]
        except Exception as ex:  # noqa: BLE001
            log(f"Wikidata {cont} countries: FAILED {ex}")
            continue
        for q in countries:
            try:
                part = wd_query(WD_STATIONS.replace("%SCOPE%", f"VALUES ?country {{ wd:{q} }}"))
                rows += part
            except Exception as ex:  # noqa: BLE001
                log(f"Wikidata {q}: FAILED {ex}")
            time.sleep(1)
        log(f"Wikidata {cont}: {len(countries)} countries done")
    if not rows:
        raise RuntimeError("no Wikidata results")
    # Rows repeat per label/city; keep one per station and frequency, preferring an English name.
    best = {}
    for b in rows:
        cc = b["cc"]["value"].upper()
        if cc in skip or cc == "US" or not re.match(r"^[A-Z]{2}$", cc):
            continue
        key = (b["item"]["value"], b["f"]["value"], b["u"]["value"])
        nm = b.get("name", {})
        rank = 0 if nm.get("xml:lang") == "en" else 1 if nm.get("xml:lang") == "mul" else 2 if nm else 3
        if b.get("c1"):
            rank -= 0.5
        if key not in best or rank < best[key][0]:
            best[key] = (rank, b)
    per = {}
    for (_item, fval, unit), (_r, b) in best.items():
        cc = b["cc"]["value"].upper()
        hz = float(fval) * (1e6 if unit.endswith("Q732707") else 1e3)  # MHz or kHz
        m = POINT.search(b.get("c1", b.get("c3", {})).get("value", ""))
        if not m:
            continue
        lon, lat = float(m.group(1)), float(m.group(2))
        name = b.get("name", {}).get("value", "")
        call = b.get("call", {}).get("value", "") or name
        if not call:
            continue
        l = line("AM" if hz < 2e6 else "FM", hz / 1000, call, name, b.get("cityName", {}).get("value", ""), cc,
                 lat, lon, 0)
        if l:
            per.setdefault(cc, set()).add(l)
    log(f"Wikidata: {len(rows)} rows, {len(best)} stations; {len(per)} countries: "
        f"{sorted((k, len(x)) for k, x in per.items())}")
    return per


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
    if only:  # a partial rebuild keeps every list it isn't rebuilding
        for cc, meta in old.items():
            rebuilding = cc in only or (meta.get("community") and "WD" in only)
            if not rebuilding and os.path.exists(os.path.join(outdir, f"{cc}.txt")):
                index["countries"][cc] = meta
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
    if not only or "WD" in only:
        try:
            for cc, lines in build_wikidata(print, set(index["countries"])).items():
                if len(lines) < 3:
                    continue
                with open(os.path.join(outdir, f"{cc}.txt"), "w", encoding="utf-8") as f:
                    f.write("\n".join(sorted(lines)) + "\n")
                index["countries"][cc] = {"count": len(lines), "source": "Wikidata (CC0), community-maintained",
                                          "updated": index["updated"], "community": True}
        except Exception as ex:  # noqa: BLE001
            failed.append("WD")
            print(f"Wikidata: FAILED: {type(ex).__name__}: {ex}", flush=True)
            for cc, meta in old.items():
                if meta.get("community") and cc not in index["countries"]:
                    index["countries"][cc] = meta
    # Size and SHA-256 of every list, so a radio can reject a cut-off or garbled download.
    import hashlib
    for cc, meta in index["countries"].items():
        data = open(os.path.join(outdir, f"{cc}.txt"), "rb").read()
        meta["bytes"] = len(data)
        meta["sha256"] = hashlib.sha256(data).hexdigest()
    with open(os.path.join(outdir, "index.json"), "w") as f:
        json.dump(index, f, indent=1)
    print("failed:", failed or "none")


if __name__ == "__main__":
    main()
