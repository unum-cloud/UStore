# Document Headers

`docs/` keeps JSON documents as values of the blob stores, and adds what a document needs on top: parsing, field paths, the RFC modifications and the fold that replays them.
yyjson parses and writes every document, and StringZilla's subdocuments engine locates fields across a batch.

## Files

- `ram_store.hpp`: `documents_by_key_store`, the RAM store of a documents collection, edited in place.
- `nvme_store.hpp`: `nvme_store` of a documents collection, keyed by document UUID and folded by `json_fold_t`.
- `json_values.hpp`: documents parsed with yyjson into an arena, and conversions between their values and gathered columns.
- `json_cells.hpp`: how one field of one document converts into a cell, as constexpr steps the host and every device share.
- `json_paths.hpp`: fields translated into JSONPath and resolved for a batch of documents in one StringZilla pass.
- `json_patch.hpp`: RFC 6902 patches, RFC 7386 merges, and field-level inserts, updates and upserts.
- `json_fold.hpp`: `json_fold_t`, which replays modifications of one field each in commit order.
- `vram_gather.cuh`: the documents of a gather as a device holds them, and the steps its kernels share.

## Field Paths

A field is a top-level key or an RFC 6901 JSON Pointer, and `json_paths.hpp` translates each into a chain of JSONPath prefixes.
One StringZilla pass then resolves every field of a batch into the same values yyjson's lookup finds, handing a batch back to yyjson where the pass cannot read it as yyjson does.

## Document Folds

On the NVMe engine, a whole document is a write, while a field write, a patch or a merge appends a change delta of one modification each.
`json_fold_t` replays the chain exactly as a read-modify-write would, and composes it without a base where that is sound for every base: after the newest closing write, the chain folds into one value.

## Limits

A document is stored as JSON text, so reading it back may not return the exact bytes written.
Modifications follow open RFCs rather than a query language, and nothing indexes a field's values.
