# Project tools

## Dialogue fragment generator

`dialogue_gen.py` is a standalone helper for generating dialogue JSON batches
for the separate Patroll content pipeline. It is not part of the C++ simulation
build or runtime.

Requirements: Python 3 and the `requests` package (`python3 -m pip install -r tools/requirements.txt`). The script calls a locally
running Ollama-compatible API at `http://localhost:11434` and writes generated
files to `data/patroll/generated/` relative to the repository root.

Run it from the repository root:

```sh
python3 tools/dialogue_gen.py
```

Generated data is intentionally excluded from Git; retain or back it up
separately if it is valuable.
