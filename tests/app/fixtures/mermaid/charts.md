# Charts

```mermaid
pie showData
    title Pets adopted
    "Dogs" : 386
    "Cats" : 85
    "Rats" : 15
```

```mermaid
gantt
    title A plan
    dateFormat YYYY-MM-DD
    section Design
        Sketch         :done, a1, 2024-01-01, 5d
        Review         :active, a2, after a1, 3d
    section Build
        Code           :crit, b1, after a2, 7d
        Release        :milestone, after b1, 0d
```

```mermaid
xychart-beta
    title "Sales"
    x-axis [jan, feb, mar, apr]
    y-axis "Revenue" 0 --> 100
    bar [20, 45, 70, 90]
    line [25, 40, 65, 85]
```

```mermaid
quadrantChart
    title Reach and engagement
    x-axis Low Reach --> High Reach
    y-axis Low Engagement --> High Engagement
    quadrant-1 Expand
    quadrant-2 Promote
    quadrant-3 Re-evaluate
    quadrant-4 Improve
    Campaign A: [0.3, 0.6]
    Campaign B: [0.7, 0.2]
```

```mermaid
sankey-beta
Solar,Grid,60
Wind,Grid,40
Grid,Homes,70
Grid,Industry,30
```

```mermaid
radar-beta
    title Skills
    axis a["Speed"], b["Power"], c["Range"]
    curve one["First"]{4, 3, 5}
    curve two["Second"]{2, 5, 3}
    max 5
```

```mermaid
treemap-beta
"Fruit"
    "Apples": 30
    "Pears": 20
"Vegetables"
    "Carrots": 25
```

```mermaid
packet-beta
    0-15: "Source Port"
    16-31: "Destination Port"
    32-63: "Sequence Number"
```
