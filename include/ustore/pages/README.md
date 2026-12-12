# Page Headers

`pages/` keeps markup documents as ordered trees of keyed elements, so an edit addresses one element by key instead of rewriting the page.
Each page is one value of the blob stores: its current shape as a dense element tree.

## Files

- `ram_store.hpp`: `pages_by_key_store`, the RAM store of a pages collection, edited in place.
- `nvme_store.hpp`: `nvme_store` of a pages collection, keyed by page UUID and folded by `page_fold_t`.
- `element_tree.hpp`: a page as an ordered tree of keyed elements, its dense form, and a view addressing subtrees in place.
- `page_edits.hpp`: the edit record of every call of `c/ustore/pages.h` and its serialized form.
- `page_fold.hpp`: `page_fold_t`, which applies chains of edits in commit order into a page's current shape.
- `markup.hpp`: XML and plain text import and render, and XPath spans through StringZilla's subdocuments.

## Element Trees

Every element holds a 16-byte key, a kind, a name, ordered attributes and a run of text, and the page key doubles as the key of its root.
The dense form lays the tree out so a view finds a subtree by element key without decoding the rest.
Importing a rendering renders it again byte for byte.

## Page Folds

On the NVMe engine, an import writes the whole tree, while every other edit appends a change delta, so two transactions editing one page both commit.
Edits apply forgivingly, since concurrent transactions that watch nothing may commit edits whose targets another removed: an edit of a missing element does nothing rather than leaving the page unreadable.

## Limits

XML and plain text import and render today.
HTML, Markdown and the JSON tree answer `status_code_t::unsupported_k`, as the [C guide](../../../c/README.md#platform-notes) notes.
