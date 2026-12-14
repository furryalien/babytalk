# Scribe's word language model

`english.slm` lets the decoder (`../core/ctcdec.c`) prefer real, likely English words over the speech model's raw spelling.

**Contents:** the 50,000 commonest words and the 250,000 most useful word pairs. Each pair is ranked by how much it improves on the single-word estimate, times how often it occurs. The file is 2.5 MB.

**Source:** LibriSpeech's pruned 3-gram model, `3-gram.pruned.3e-7.arpa.gz` (13.7 MB), from https://www.openslr.org/11/. It is public domain, and was trained on 14,500 public-domain books.

To rebuild it, or to make a larger or smaller one:

```bash
python3 mklm.py 3-gram.pruned.3e-7.arpa.gz english.slm --words 50000 --bigrams 250000
```

On the board the file lives in its own 2.9 MB flash partition and is read in place, so keep it under 3,080,192 bytes.

The format is documented at the top of `mklm.py`. It is fixed-size little-endian arrays: the sorted word list, unigram and backoff log-probabilities, and word-pair rows.
