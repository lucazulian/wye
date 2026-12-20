# More

```mermaid
journey
    title A working day
    section Morning
      Make tea: 5: Me
      Commute: 2: Me, Cat
    section Evening
      Sleep: 4: Me
```

```mermaid
timeline
    title History
    2002 : LinkedIn
    2004 : Facebook : Google
    2006 : Twitter
```

```mermaid
gitGraph
    commit
    branch develop
    checkout develop
    commit
    checkout main
    merge develop
    commit tag: "v1.0"
```

```mermaid
mindmap
  root((Ideas))
    Origins
      Long history
    Uses
      Notes
      Plans
```

```mermaid
kanban
  todo[To do]
    t1[Write the docs]
  doing[In progress]
    t2[Fix the build]@{ ticket: MC-12, priority: 'High' }
```

```mermaid
block-beta
    columns 3
    a["Front"] b["Back"] c["Store"]
    a --> b
    b --> c
```

```mermaid
architecture-beta
    group api(cloud)[API]
    service db(database)[Database] in api
    service server(server)[Server] in api
    db:L -- R:server
```

```mermaid
C4Context
    title A system
    Person(user, "User", "Someone who uses it")
    System(sys, "The system", "Does the work")
    Rel(user, sys, "Uses")
```

```mermaid
requirementDiagram
    requirement fast {
        id: 1
        text: It answers in a second
        risk: high
        verifymethod: test
    }
    element server {
        type: program
    }
    server - satisfies -> fast
```
