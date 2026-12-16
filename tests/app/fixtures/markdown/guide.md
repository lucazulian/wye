# Saving a file

Wye saves a file when you ask[^save], and asks before it throws changes away.
A file of $n$ lines with $k$ changed costs $O(k \log n)$ to diff.

The cost of a save, with $s$ the size in bytes:

$$
t \approx \frac{s}{10^{6}} + \sqrt{\sum_{i=1}^{n} \delta_i^2}
$$

```mermaid
graph TD
    A[Cmd+S] --> B{Changed on disk?}
    B -->|no| C(Write the file)
    B -->|yes| D[Ask what to keep]
    D -- keep mine --> C
    D -.-> E((Reloaded))
    C ==> F((Saved))
```

Formatting on save is a setting[^fmt].

[^save]: With Cmd+S, or File > Save.
[^fmt]: `format_on_save`, off by default.
