# Diagrams

```mermaid
sequenceDiagram
    autonumber
    actor Ann
    participant W as Web server
    participant D as Database
    Ann->>+W: Open the page
    W->>D: Read the orders
    D-->>W: Twelve rows
    W-->>-Ann: The page
    Note over W,D: Every query is logged
```

```mermaid
pie showData title Time spent
    "Reading" : 45
    "Writing" : 30
    "Testing" : 25
```

