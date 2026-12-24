- Author: Zakariae Tafjouti aka `x86byte`.
- last Updated: `Jan 24 2026` 
---
# SQL Executor, Catalog & User Table Storage

Welcome to the **Execution Layer**—the heart and muscle of our custom SQL Database. While other parts of the engine handle parsing and optimization, this layer is where "The Plan" becomes "The Reality." 

Our mission is to turn abstract query instructions into fast, reliable data operations.

---

## Architectural Flow
The Executor is the orchestrator. It sits between the **Metadata (Catalog)** and the **Raw Data (Storage)**.

```text
       ┌──────────────────────────┐
       │      SYSTEM CATALOG      │
       │  (Schema, Types, Offsets)│
       └─────────────┬────────────┘
                     │
            (1) Metadata Lookup
          (Gets table structure)
                     │
                     ▼
       ┌──────────────────────────┐             (2) Fetch Real Rows
       │        EXECUTOR          │ <────────── (Reads raw data)
       │ ──────────────────────── │             ┌───────────────────┐
       │  [ Execution Operators ] │             │ USER TABLE STORAGE│
       │  - Scan    - Insert      │             │  (Raw Data/Bytes) │
       │  - Update  - Delete      │             └───────────────────┘
       └─────────────┬────────────┘
                     │
            (3) Apply Logic
          (Calculations & Filtering)
                     │
                     ▼
       ┌──────────────────────────┐
       │      QUERY RESULTS       │
       │   (Rows to the User)     │
       └──────────────────────────┘
```

*   [Diagram Link of the Architectural Flow](https://miro.com/diagramming/online/board/uXjVGLELeN8=/?boardAccessToken=kUdzUHG9yO5kdhsB8jQaCmiXl9MISIkt)

---

## 1. The Catalog (Metadata Management)
The Executor is "blind" without the Catalog. The Catalog is our database’s dictionary.

*   **Design:** We define what a table is (Names, IDs), what columns it has, and what indexes exist.
*   **Metadata Lookup:** Before the Executor can read a row, it asks the Catalog:
    *   *"What is the data type of column 'age'?"*
    *   *"At what byte offset does the 'username' start in the raw row?"*
*   **Storage:** We store these definitions in specialized **System Tables**, ensuring the schema survives a database restart.

---

## 2. The Executor (The Runtime Engine)
The Executor implements the **Operators**—the functional units of SQL.

### Execution Operators
We implement the "Big Four" and more:
*   **Scan:** Sequentially reading through a table or using an Index.
*   **Insert:** Adding new data while validating types.
*   **Update/Delete:** Modifying existing records.
*   **Row-Level Interaction:** We don't just move files; we manipulate **Tuples** (rows) inside memory buffers provided by the storage engine.

### Index Maintenance
When data changes, the Executor is responsible for "The Sync." If you `UPDATE` a user's name, the Executor must immediately tell the **Index Storage** to update the B-Tree so searches stay accurate.

---

## Deep Dive: Execution Examples

### Example A: The Sequential Scan (`SELECT * FROM users`)
1.  **Lookup:** Executor asks Catalog: "How wide is a `users` row?" (e.g., 64 bytes).
2.  **Request:** Executor tells Storage Engine: "Give me every 64-byte block from the `users` file."
3.  **Output:** Executor formats these bytes into a result set for the user.

### Example B: Expression Calculation (`SELECT a + b`)
How do we handle math?
1.  **Plan:** The Executor receives an expression tree for `Add(Column_A, Column_B)`.
2.  **Mapping:** It uses the Catalog to find that `a` is at offset 0 and `b` is at offset 4.
3.  **Execution:**
    *   For every row, it extracts the 4 bytes from offset 0 and 4.
    *   It performs the **Arithmetic Logic** in CPU memory.
    *   It produces a new "virtual" column for the result.


---

## How the Executor Processes Logic (Examples)

The Executor doesn't understand "SQL text." It understands **Operators** and **Iterators**. Here is how it handles common scenarios:

### 1. Filtering Logic (`WHERE` Clause)
**SQL:** `SELECT name FROM users WHERE age > 18;`

**Executor Internal Logic:**
The `Filter` operator wraps a `Scan` operator. For every row pulled from storage, it performs this check:
```C
    for(auto row : table_scan)
    {
        auto age_value = row.get_field(8, "INT");
        if (age_value > 18)
            return row;
        else
            continue;
    }
```

### 2. Calculation Logic (`Arithmetic`)
**SQL:** `SELECT name, salary * 1.1 AS bonus FROM employees;`

**Executor Internal Logic:**
The `Projection` operator calculates new values on the fly:
```C
    auto row = child_operator.next();
    size_t base_salary = row.get_field(12);
    return (base_salary * 1.1);
```

---

## Interfaces & Control
The Executor doesn't act alone. It has three primary connection points:

1.  **Execution Plan Consumer:** It takes the "Plan Tree" from the Optimizer. It doesn't question the plan; it just executes it.
2.  **Storage & Index Engine:** It uses a standard API to talk to the disk. It doesn't care *how* bytes are saved, only *that* they are saved.
3.  **Transaction Manager:** **CRITICAL.** The Executor must respect "Isolations." It asks: *"Can I see this row?"* or *"Am I allowed to lock this table for writing?"*

---

## Deliverables
Our progress is measured by these three items:
*   **Design Document:** Technical specs for the Catalog layout and Operator logic.
*   **Flow Diagrams:** Visual maps of how data moves from a file to a result set.
*   **Resolution Examples:** Step-by-step guides showing how we turn `Table.Column` into `Memory_Address`.

---

> **Developer Note:** The goal is separation of concerns. The Catalog knows **WHAT**, the Storage knows **WHERE**, and the Executor knows **HOW**. By building it this way, we ensure our database is modular and fast.

---
**Build status:** In Research Phase | **Target:** Custom SQL Engine
