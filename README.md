Local-station data for the radio, rebuilt weekly by `.github/workflows/stations.yml`.
`t/<lat>_<lon>.txt`: the stations in each 2° map tile (south-west corner), one per line,
`band|khz|call|name|city|region|lat|lon|kw|hours|stream|types`; `t/<lat>_<lon>.json`: per
10° block, each tile's size and SHA-256 and the sources used. `c/`: per-country lists the
build starts from; `w/`: Wikidata answers kept between builds. Sources and licences: `index.json`.
