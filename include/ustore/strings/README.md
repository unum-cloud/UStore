# String Headers

`strings/` keys collections by whole strings rather than 16-byte keys, which is how a strings collection maps names, paths and terms onto the UUIDs every other modality takes.
The names of collections themselves live in the same stores.

## Files

- `string_keys.hpp`: `string_key_t`, the owned key of a strings collection and of a collection's name, with its order and hash, and `head_of` and `tail_of`.
- `ram_store.hpp`: `keys_by_string_store`, the RAM store of a strings collection and of the names system collection.
- `nvme_memory_run.hpp`: the memory runs of strings, keyed by whole strings on a tape and searched by their heads, and their cursor.
- `nvme_store.hpp`: `nvme_store` of a strings collection and `nvme_transaction`, the strings one database transaction writes and watches.

## Heads & Tails

A store whose cells hold 16-byte keys, as NVMe runs do, files a string under its head, its leading 15 bytes and its length byte, and keeps the bytes past the head, its tail, beside the cells.
Heads order as their strings do wherever they differ, so a search compares heads first and tails only between equal heads.
Strings order by their bytes, unsigned, so a prefix walk is an ordered walk of the store's own keyspace.

## Joined Transactions

A strings collection's writes and watches join a database transaction as a share of it, so a name and the document it names commit together.

## Limits

Every value of a strings collection is one 16-byte key, so it holds no empty values and refuses `ustore_drop_mode_values_k`.
