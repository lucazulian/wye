# Structure

```mermaid
sequenceDiagram
    autonumber
    actor Ann
    participant W as Web server
    Ann->>+W: Open the page
    W-->>-Ann: The page
    Note over Ann,W: Every request is logged
    loop Every minute
        Ann-)W: Ping
    end
```

```mermaid
classDiagram
    class Animal {
        <<abstract>>
        +String name
        +eat(food) bool
    }
    class Duck {
        +swim()
    }
    Animal <|-- Duck : is a
    Duck "1" *-- "2" Wing
```

```mermaid
stateDiagram-v2
    [*] --> Still
    Still --> Moving : push
    Moving --> Still : stop
    Moving --> Crash
    Crash --> [*]
```

```mermaid
erDiagram
    CUSTOMER ||--o{ ORDER : places
    ORDER ||--|{ LINE_ITEM : contains
    CUSTOMER {
        string name
        string email PK
    }
```
