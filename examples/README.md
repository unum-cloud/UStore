# Examples

Six scripts over the Python API, each putting one modality of the database to work.
They target the CPython extension `ustore.lib` and the pure-Python views beside it, so a script runs as soon as the wheel and whatever it draws with are installed.

## The Examples

Each script opens with a docstring naming what it demonstrates, what it needs installed and how to run it.

| Script                     | What it shows                                                  | Needs                          |
| :------------------------- | :------------------------------------------------------------- | :----------------------------- |
| `banks_atm_olap.py`        | Batched rows packed into one blob per key, aggregated on a GPU | `cudf`, `cuxfilter`, `pyarrow` |
| `browser.py`               | Documents, a graph and images browsed side by side             | `streamlit`, `requests`        |
| `community.py`             | Louvain communities over a graph collection, drawn             | `networkx`, `matplotlib`       |
| `consistent_dict.py`       | A native `dict` timed against a collection                     | `numpy`                        |
| `dataloader.py`            | Collection keys batched into a PyTorch loader                  | `torch`                        |
| `movie_recommendations.py` | Recommendations over two graphs, edited in one transaction     | `matplotlib`, `requests`       |

`consistent_dict.py`, `community.py` and `movie_recommendations.py` need nothing the project does not already test with, while the other three run only where PyTorch, Streamlit or RAPIDS are present.

## Modalities

`consistent_dict.py` and `dataloader.py` stay on plain binary collections.
The first times a native `dict` against a persistent one across three write paths, two read paths, a full scan and the engine's sampling, where `write` given one value broadcasts it across a whole key array.
The second wraps a collection as a map-style dataset for a PyTorch `DataLoader`, with a sampler that draws keys either from `scan_keys` or from the engine's own `sample`.

`community.py` and `movie_recommendations.py` work on graph collections through the NetworkX-compatible views in `ustore.graph_view`.
The first mirrors Zachary's karate club into a graph collection, reads the edges back out and partitions both copies with NetworkX's Louvain, so the two answers can be compared.
The second walks a follow graph and a views graph to rank unseen movies, then edits both graphs in a single transaction when the user dislikes a recommendation, and publishes a movie's document beside its poster blob in another.

`browser.py` renders documents, a graph and images from one database in a Streamlit app, keeping its photographs in an ordinary binary collection.
`banks_atm_olap.py` packs whole batches of ATM withdrawals into fixed-width blobs, one key per batch, then aggregates them on the GPU behind a choropleth map.

## RAPIDS & cuxfilter

cuxfilter reached end of life with RAPIDS 26.06, its final release, and cuSpatial stopped publishing after 25.04.
`banks_atm_olap.yml` therefore pins the whole RAPIDS stack at 26.06 and drops cuSpatial, which the example never used.
Create it with `conda env create -f examples/banks_atm_olap.yml`, and set `channel_priority` from the command line, since a Conda environment file cannot hold it.
