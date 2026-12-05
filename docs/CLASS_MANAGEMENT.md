# KMS Class & Roster Management Specification

## 1. Academic Data Model

A KMS Class represents an academic course offering with associated instructor and student rosters:

```json
{
  "classId": "cls-uuid-1234",
  "courseCode": "CS3012",
  "courseName": "Operating Systems Laboratory",
  "section": "A",
  "academicYear": "2026-2027",
  "semester": "Odd",
  "assignedFacultyId": "fac-uuid-5678",
  "assignedFacultyEmail": "prof.smith@karunya.edu",
  "assignedFacultyName": "Prof. John Smith",
  "labRoom": "Computing Lab 4",
  "scheduleTiming": "Monday 08:30-11:30",
  "enrolledStudentIds": ["stu-uuid-001", "stu-uuid-002"],
  "revision": 4,
  "updatedAtMs": 1700000000000,
  "deleted": false
}
```

---

## 2. Invariants & Rules

### 2.1 One-Student-One-Class Invariant
- **Rule**: At any moment in time, a student can belong to **at most one active class**.
- **Enforcement**: If an administrator or faculty attempts to assign `Student A` (already enrolled in `Class 1`) to `Class 2`, the server rejects the request with **HTTP 409 Conflict** and returns detailed conflict metadata:
  ```json
  {
    "error": "Conflict: Student already enrolled in another active class",
    "conflictClassId": "cls-uuid-1234",
    "conflictCourseCode": "CS3012",
    "studentId": "stu-uuid-001"
  }
  ```
- **Explicit Transfer**: Moving a student requires explicit invocation of `/api/v1/classes/:id/transfer-student` with `"forceTransfer": true`.

### 2.2 Faculty Multi-Class & Database Resolution
- Faculty can teach 0 to $N$ classes.
- A class can have 0 or 1 assigned faculty.
- When assigning faculty, the client sends `facultyId`. The server resolves `assignedFacultyEmail` and `assignedFacultyName` directly from authoritative database records. Client-supplied free-text faculty names are discarded.

### 2.3 Cascading Deletions & Referential Consistency
- **Class Deletion**: Deleting a class removes all student assignments (`assignedClassId` and `assignedClassName` set to empty string for all enrolled students), records a tombstone (`deleted: true`), logs an audit event, and notifies replication peers.
- **Student Deletion**: Deleting a student removes their ID from all class rosters and revokes active device bindings.

---

## 3. Bulk CSV Roster Workflow

KMS provides a safe, two-phase bulk import pipeline:

1. **Preview Phase (`POST /api/v1/classes/:id/students-csv-preview`)**:
   - Parses CSV data (`RegistrationNumber, FullName, Email`).
   - Validates existence, role (`Student`), and cross-class enrollment status.
   - Categorizes rows into: `valid`, `alreadyAssignedElsewhere`, `notFound`, `invalidRole`, `duplicate`, `inactive`.
   - **Does NOT mutate the database**.
2. **Commit Phase (`POST /api/v1/classes/:id/students-csv`)**:
   - Enrolls only valid rows.
   - Atomically increments class revision and flushes database to disk.
