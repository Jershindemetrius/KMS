# KMS — Karunya Monitoring System

KMS (Karunya Monitoring System) is a cross-platform university laboratory examination monitoring platform designed for controlled, centralized monitoring of student computers during end-semester examinations.

KMS is designed around a **central KMS Server**, **student/faculty KMS Agents**, and a **faculty/admin KMS Console**.

The system is intended to support university computer laboratories containing Windows, macOS, and Linux machines connected through the same local network.

---

## 1. Project Overview

KMS provides a centralized platform for:

* Student and faculty account management
* Physical computer/device registration
* User-to-device authorization
* Student-to-class assignment
* Faculty-to-class assignment
* Examination session management
* Student machine monitoring
* Live/latest screen previews
* Agent health monitoring
* LAN device discovery
* Authentication and authorization
* Audit logging
* Device status tracking
* Multi-machine laboratory deployment
* Centralized database management
* Cross-platform agent support

The core design principle is:

> **A user is authorized based on identity, authenticated device, role, class membership, examination session, and requested action.**

The client application must never be trusted to make final authorization decisions.

---

# 2. Core Authorization Model

Every protected operation follows this logical chain:

```text
WHO ARE YOU?
      ↓
ARE YOU AUTHENTICATED?
      ↓
WHICH DEVICE ARE YOU USING?
      ↓
IS THE DEVICE REGISTERED?
      ↓
IS THE DEVICE ACTIVE?
      ↓
IS THIS DEVICE AUTHORIZED FOR THIS USER?
      ↓
WHAT IS YOUR ROLE?
      ↓
WHICH CLASS ARE YOU ASSOCIATED WITH?
      ↓
IS THE EXAMINATION SESSION ACTIVE?
      ↓
WHAT ACTION ARE YOU REQUESTING?
      ↓
ARE YOU AUTHORIZED FOR THAT ACTION?
      ↓
ALLOW / DENY
```

This authorization logic must be enforced by the **KMS Server**.

The console and agent must never be allowed to bypass server-side authorization.

---

# 3. High-Level Architecture

```text
                         ┌─────────────────────────┐
                         │       KMS Console       │
                         │                         │
                         │ Admin / Faculty UI      │
                         │ Monitoring UI           │
                         └────────────┬────────────┘
                                      │
                              HTTPS / WSS
                                      │
                                      ▼
                         ┌─────────────────────────┐
                         │       KMS Server        │
                         │                         │
                         │ Authentication          │
                         │ Authorization            │
                         │ Class Management         │
                         │ Session Management       │
                         │ Device Management        │
                         │ Monitoring               │
                         │ Discovery                │
                         │ Audit Logging             │
                         └────────────┬────────────┘
                                      │
                              PostgreSQL / DB
                                      │
                                      ▼
                         ┌─────────────────────────┐
                         │     Central Database     │
                         └─────────────────────────┘


       ┌──────────────────┬──────────────────┬──────────────────┐
       │                  │                  │
       ▼                  ▼                  ▼
┌─────────────┐    ┌─────────────┐    ┌─────────────┐
│ KMS Agent   │    │ KMS Agent   │    │ KMS Agent   │
│ Windows     │    │ macOS       │    │ Linux       │
│ LAB-PC-01   │    │ LAB-PC-02   │    │ LAB-PC-03   │
└─────────────┘    └─────────────┘    └─────────────┘
```

All agents communicate with the KMS Server.

Student machines must **not** connect directly to the database.

---

# 4. Main Components

## 4.1 KMS Server

The server is the authoritative component of the system.

Responsibilities include:

* User authentication
* Device authentication
* Device registration
* User/device authorization
* Class management
* Faculty assignment
* Student assignment
* Examination session management
* Agent heartbeat management
* Screen frame reception
* Monitoring authorization
* LAN discovery
* Audit logging
* Database persistence
* Conflict detection
* Session authorization

---

## 4.2 KMS Agent

The KMS Agent runs on every monitored laboratory computer.

Supported platforms:

* Windows
* macOS
* Linux

Responsibilities include:

* Device identification
* Device registration
* Hostname reporting
* MAC address reporting
* Device UUID reporting
* Operating-system information
* Heartbeat
* Authentication
* Screen capture
* Screen/frame transmission
* Server discovery
* Reconnection
* Session participation
* Monitoring state

The agent should not determine whether the student is authorized.

The server makes that decision.

---

## 4.3 KMS Console

The KMS Console is used by:

### Administrator

Administrators can:

* Create users
* Manage users
* Manage devices
* Assign devices
* Create classes
* Assign faculty
* Assign students
* Manage examination sessions
* Monitor system health
* Review audit information

### Faculty

Faculty can:

* Log in
* View assigned classes
* View enrolled students
* Start/monitor authorized examination sessions
* View authorized student screens
* Monitor agent/device status

Faculty must not be able to access classes belonging to another faculty member.

---

# 5. User Roles

KMS supports three primary roles.

## Administrator

```text
ADMIN
```

Administrative privileges include:

* User management
* Device management
* Class management
* Faculty assignment
* Student assignment
* Examination management
* System monitoring
* Audit access

---

## Faculty

```text
FACULTY
```

Faculty access is restricted to:

* Their assigned classes
* Students belonging to those classes
* Active examination sessions they are authorized to manage
* Authorized monitoring operations

A faculty member must not gain access to another faculty member's class simply by changing a class ID in a request.

---

## Student

```text
STUDENT
```

Student access is restricted to:

* Their own account
* Their authorized device
* Their assigned class
* Their active examination session

A student must not be able to:

* Change their device identity
* Change their class
* Access another student's information
* Access another student's screen
* Start unauthorized examination sessions

---

# 6. Device Identity

Each physical computer is represented as a KMS Device.

The preferred identity model is:

```text
Device UUID
     +
Cryptographic Device Credential
     +
Hostname
     +
MAC Address
```

## Device UUID

The Device UUID is the primary stable software identity.

It should survive normal application restarts and should not be regenerated every time the agent launches.

---

## Hostname

The hostname is stored as device metadata.

Example:

```text
LAB-PC-01
```

Hostname is useful for:

* Admin display
* Laboratory inventory
* Troubleshooting
* Physical identification

Hostname must not be the sole authentication mechanism.

---

## MAC Address

The MAC address is useful for:

* Device inventory
* Device identification
* Duplicate detection
* Troubleshooting
* Physical-network correlation

MAC address must **not** be used as the only authorization mechanism.

MAC addresses can potentially be changed or spoofed.

---

# 7. Device Registration Workflow

A new KMS Agent should automatically identify itself.

Example:

```text
Agent starts
    ↓
Collect Device UUID
    ↓
Collect Hostname
    ↓
Collect MAC address
    ↓
Collect OS information
    ↓
Discover KMS Server
    ↓
Register device
    ↓
Server creates/updates device record
    ↓
Device appears in Admin → Devices
```

A newly installed device should normally appear as:

```text
PENDING
```

or:

```text
UNASSIGNED
```

It should not automatically become a student or faculty machine.

---

# 8. Device Assignment

The recommended administrator workflow is:

```text
Admin
  ↓
Devices
  ↓
Select LAB-PC-01
  ↓
Assign User
  ↓
Select Student / Faculty
  ↓
Confirm
```

The administrator should normally **not manually type the MAC address or hostname**.

The agent reports these automatically.

Example:

```text
Student:
    Rahul Kumar

Register Number:
    23CS001

Class:
    CSE-A

Device:
    LAB-PC-01

MAC:
    AA:BB:CC:DD:EE:01

Device UUID:
    <UUID>
```

---

# 9. User ↔ Device Authorization

The system must enforce the relationship between the account and physical computer.

Example:

```text
Rahul
   │
   └── Authorized Device
           │
           └── LAB-PC-01
```

If Rahul attempts to log in from another computer:

```text
Rahul
   │
   └── LAB-PC-20
```

the server must reject the login.

Expected result:

```text
DEVICE_MISMATCH
```

The decision must happen on the server.

---

# 10. Device Transfer

Devices may need to be reassigned.

Example:

```text
Before:

Rahul → LAB-PC-01
```

Administrator performs a transfer:

```text
Admin → Transfer Device Assignment
```

After:

```text
Rahul → LAB-PC-20
```

The old authorization must immediately become invalid.

Therefore:

```text
Rahul → LAB-PC-01     ❌
Rahul → LAB-PC-20     ✅
```

Device transfers should be:

* Explicit
* Authenticated
* Audited
* Server-controlled

---

# 11. Device Revocation

A device may be blocked or revoked.

Example states:

```text
PENDING
ACTIVE
OFFLINE
BLOCKED
REVOKED
UNASSIGNED
```

A revoked device must not be allowed to authenticate as an authorized examination device.

---

# 12. OS Reinstallation / Device Replacement

A device identity must not silently change without administrator approval.

If the agent detects a new Device UUID after:

* OS reinstall
* Major hardware/software change
* Agent reinstallation
* Device replacement

the server should treat the device as a new/pending device unless the replacement workflow explicitly authorizes it.

This prevents unauthorized machines from silently inheriting an old user's authorization.

---

# 13. Student Rules

The recommended academic model is:

```text
Student
   ↓
0 or 1 active class
   ↓
0 or 1 active device
```

A student must not silently belong to multiple active classes.

If a student is already assigned to another class:

```text
STUDENT_ALREADY_ASSIGNED
```

should be returned.

An explicit transfer operation can be used when necessary.

---

# 14. Faculty Rules

Faculty can teach multiple classes.

```text
Faculty A
   ├── CSE-A
   ├── CSE-B
   └── CSE-C
```

Each class normally has:

```text
0 or 1 assigned faculty
```

Faculty assignment must reference a valid active Faculty account.

The server must ignore arbitrary faculty identity fields supplied by an untrusted client.

---

# 15. Class Management

A class contains information such as:

```text
Class ID
Course Code
Course Name
Section
Academic Year
Semester
Faculty
Laboratory
Schedule
Students
```

Example:

```text
Class:
    CSE-A

Course:
    Data Structures

Faculty:
    faculty@university.edu

Lab:
    LAB-1

Students:
    23CS001
    23CS002
    23CS003
    ...
```

---

# 16. Recommended Class Workflow

The primary administrative workflow should be class-centric.

```text
Admin
  ↓
Classes & Labs
  ↓
Select Class
  ↓
Assign Faculty
  ↓
Manage Students
  ↓
Select / Import Students
  ↓
Verify Devices
  ↓
Start Examination
```

This is preferable to independently editing class fields from the Student and Faculty screens.

---

# 17. Student Enrollment

A student may be added to a class using:

* Student search
* Registration number
* Email
* User ID
* Bulk CSV import

Before enrollment, the server must validate:

1. Class exists
2. Student exists
3. User role is Student
4. Student is active
5. Student is not already assigned elsewhere
6. Student is not duplicated in the roster
7. Assignment can be persisted atomically

---

# 18. Bulk Import

CSV import should follow:

```text
Upload CSV
    ↓
Validate
    ↓
Preview
    ↓
Administrator confirms
    ↓
Atomic commit
```

The preview should identify:

```text
Total rows
Valid students
Already assigned
Not found
Wrong role
Inactive accounts
Duplicates
Invalid records
```

The system must not silently ignore service-operation failures.

---

# 19. Class Deletion

Deleting a class must not leave orphaned student assignments.

Before deletion:

```text
Check active examination session
```

If an active session exists, the system should block deletion or require an explicit close/archive workflow.

When a class is removed, associated student assignments must be cleaned up or archived consistently.

---

# 20. Student Deletion / Disablement

Students should preferably be disabled/archived rather than physically erased immediately.

When a student becomes inactive:

```text
Student → DISABLED
```

The system should:

* Prevent login
* Revoke active authorization
* Remove/disable examination participation
* Release device assignment if appropriate
* Preserve audit history

---

# 21. Examination Sessions

An examination session represents a monitored exam.

Example:

```text
Session:
    END SEMESTER EXAMINATION

Course:
    Data Structures

Class:
    CSE-A

Start:
    10:00

End:
    13:00

Status:
    ACTIVE
```

Student access must depend on session state.

Possible states:

```text
SCHEDULED
ACTIVE
PAUSED
ENDED
CANCELLED
```

---

# 22. Examination Authorization

A student must satisfy all relevant conditions:

```text
Authenticated
    +
Active Account
    +
Authorized Device
    +
Correct Class
    +
Active Exam Session
```

Only then should examination-specific functionality be allowed.

---

# 23. Server-Authoritative Time

Exam timing must be based on KMS Server time.

The system must not trust a student's local computer clock.

For example:

```text
Student PC says:
    09:30

Server says:
    10:05
```

The server's time is authoritative.

This prevents local clock manipulation from bypassing examination timing.

---

# 24. Duplicate Login Protection

The system should detect duplicate use of the same account.

Example:

```text
Rahul
   ├── LAB-PC-01
   └── LAB-PC-20
```

The server must apply the configured duplicate-session policy.

Possible policy:

```text
ONE ACTIVE STUDENT SESSION
```

Any additional login should be denied or require explicit administrator intervention.

---

# 25. Offline / Network Failure

Unlimited offline examination access is not acceptable for a centralized monitoring system.

The system should use a bounded reconnect/grace policy.

Example:

```text
Connected
    ↓
Temporary network failure
    ↓
Grace period
    ↓
Reconnect
    ↓
Continue
```

If the agent remains disconnected beyond the configured policy:

```text
Monitoring unavailable
```

and the server may terminate or suspend the authorized session.

---

# 26. Heartbeat

Agents periodically send heartbeat information.

Example:

```text
Device UUID
Device status
Agent version
Timestamp
Session ID
Network state
```

The server uses this to determine whether the device is:

```text
ONLINE
OFFLINE
```

Heartbeat information can also be used for:

* Monitoring
* Troubleshooting
* Exam-day dashboards
* Failure detection

---

# 27. LAN Discovery

KMS includes LAN discovery infrastructure.

The intended deployment model is:

```text
KMS Agent
     ↓
Discover KMS Server
     ↓
Connect
```

Automatic discovery should be the normal path.

A manual server address should remain available as a fallback.

For example:

```text
Automatic:
    Discover KMS Server

Fallback:
    KMS_SERVER_HOST
    KMS_SERVER_PORT
```

---

# 28. Screen Monitoring

The KMS Agent captures the student's screen.

Current platform support includes:

### Windows

Windows screen capture is implemented using native Windows graphics APIs.

### macOS

macOS uses ScreenCaptureKit.

### Linux

Linux capture depends on the selected desktop/display environment and capture backend.

---

# 29. Current Screen Transport

The current implementation includes a frame-based monitoring pipeline:

```text
Screen Capture
      ↓
Captured Frame
      ↓
QOI Compression
      ↓
Authenticated HTTP Upload
      ↓
KMS Server
      ↓
Latest Frame Cache
      ↓
KMS Console
```

This provides latest-frame/preview functionality.

It should not be described as full live-video streaming.

---

# 30. Live Video Architecture

For a final high-performance examination deployment, continuous live screen monitoring should use a proper media transport.

Recommended architecture:

```text
Student Agent
      │
      │ authenticated signaling
      ▼
 KMS Server
      │
      │ authorization/signaling
      ▼
 Faculty Console
      │
      ▼
 WebRTC / Real-time Media
```

A real video codec and real media transport should be used.

Possible codecs include:

* H.264
* VP8
* VP9

depending on platform and deployment requirements.

The existing QOI frame system can remain useful for:

* Thumbnail previews
* Debugging
* Fallback monitoring
* Low-bandwidth previews

---

# 31. Screen Access Authorization

Screen retrieval must never depend solely on knowing a:

```text
studentId
```

or:

```text
deviceId
```

The server must verify:

```text
Faculty identity
       ↓
Faculty's assigned class
       ↓
Student belongs to class
       ↓
Student session is active
       ↓
Student device is authorized
       ↓
Requested screen belongs to authorized student
```

Changing a URL or request parameter must not provide access to another student's screen.

---

# 32. Database Architecture

## Development

The current project contains a JSON-backed persistence implementation.

This is useful for:

* Development
* Local testing
* Prototyping

However, JSON should not be the final authoritative production database for a multi-machine examination deployment.

---

# 33. Production Database

The recommended production database is:

```text
PostgreSQL
```

Architecture:

```text
Student Agent
      │
      ▼
KMS Server
      │
      ▼
PostgreSQL
```

Agents must never directly access PostgreSQL.

The KMS Server is the only component responsible for database access.

---

# 34. Recommended Database Entities

A production database should contain entities similar to:

```text
users
classes
class_students
class_faculty
devices
device_assignments
exam_sessions
session_participants
agent_connections
audit_logs
```

Additional tables may be introduced as required.

Database constraints should enforce:

* Foreign keys
* Unique device UUID
* Unique appropriate MAC identity
* Unique user relationships
* Class membership consistency
* Active assignment constraints
* Transactional updates

---

# 35. Database Transactions

Related changes must be atomic.

For example:

```text
Assign Student to Class
```

requires:

```text
Update class roster
       +
Update student's assigned class
       +
Audit assignment
       +
Synchronization/update notification
```

These operations must not leave the system in a partially updated state.

---

# 36. Data Consistency

The project currently contains both:

```text
UserRecord.assignedClassId
```

and:

```text
ClassRecord.enrolledStudentIds
```

These representations must always remain consistent.

The preferred approach is to centralize membership mutations in server-side service operations.

Example:

```text
assignStudentToClass()
removeStudentFromClass()
bulkAssignStudentsToClass()
transferStudentClass()
```

No UI should directly manipulate database state.

---

# 37. API Design

All APIs should have a single authoritative contract.

Recommended examples:

```text
GET    /api/v1/classes
GET    /api/v1/classes/:id
GET    /api/v1/classes/:id/students
GET    /api/v1/classes/:id/eligible-students

POST   /api/v1/classes
POST   /api/v1/classes/:id/faculty
DELETE /api/v1/classes/:id/faculty

POST   /api/v1/classes/:id/students
POST   /api/v1/classes/:id/students/bulk
DELETE /api/v1/classes/:id/students/:studentId

POST   /api/v1/classes/:id/roster/preview
POST   /api/v1/classes/:id/roster/import   (single handler; also serves /students/bulk)

GET    /api/v1/devices
GET    /api/v1/devices/available | /assigned | /grid
GET    /api/v1/devices/:id/screen | /by-mac/:mac/screen   (MAC resolved to device id)
POST   /api/v1/devices/register
POST   /api/v1/devices/heartbeat
POST   /api/v1/devices/:id/input | /clipboard   (takeover, session-policy gated)
PUT    /api/v1/devices/:id | /devices/:id/status   (status: Online/Offline/InSession/Approved/PendingApproval/Disabled)

POST   /api/v1/remote/lock-all | /unlock-all | /message | /broadcast | /open-url | /power
POST   /api/v1/remote/enforce-rules   (writes ACTIVE session policy; 404 with no session)

GET    /api/v1/ws   (RFC 6455 upgrade, bearer/device token required)
```

Auth model: no token → `401`; valid session + insufficient role → `403`;
structured `{error, message}` bodies; reason phrases match status codes.
Device status and class timing accept the documented aliases (`timing`,
`currentIpAddress`, `macAddresses`, `osType`) but responses use canonical keys.
Legacy non-`/api/v1` aliases (`/devices/:id/screen`, `/heartbeat`,
`/sync/snapshot`) share handlers with canonical paths and identical auth.

Client and server route definitions must remain synchronized.

---

# 38. Structured Errors

The server should return structured errors.

Examples:

```text
INVALID_CREDENTIALS
DEVICE_NOT_REGISTERED
DEVICE_MISMATCH
DEVICE_BLOCKED
DEVICE_REVOKED
USER_DISABLED
STUDENT_ALREADY_ASSIGNED
CLASS_NOT_FOUND
FACULTY_NOT_FOUND
FACULTY_NOT_AUTHORIZED
SESSION_NOT_ACTIVE
DUPLICATE_LOGIN
UNAUTHORIZED_SCREEN_ACCESS
INVALID_DEVICE_ID
CONFLICT
```

This allows the console to show meaningful messages instead of generic failures.

---

# 39. Authentication

Authentication must use secure credentials.

The server must never trust:

```text
client-provided role
client-provided user ID
client-provided class ID
client-provided faculty identity
client-provided device identity
```

These values must be validated against authoritative server-side records.

---

# 40. Device Credentials

Device identity should be combined with a cryptographic credential.

Conceptually:

```text
Device UUID
       +
Private device credential
       ↓
Authenticated device
```

The private credential should not be exposed to users.

If a device is revoked, its credential must no longer authorize access.

---

# 41. Transport Security

Production deployment must use:

```text
HTTPS
```

for HTTP APIs and:

```text
WSS
```

for secure WebSocket communication.

Plain HTTP should only be used for controlled local development/testing.

Sensitive information must not traverse the production LAN in plaintext.

---

# 42. WebSocket

KMS contains WebSocket infrastructure.

WebSocket is appropriate for:

* Control messages
* Session events
* Heartbeats
* Notifications
* Signaling

WebSocket should not automatically be treated as the video transport.

For high-quality continuous screen video, a proper real-time media solution should be used.

---

# 43. Multi-Server Architecture

If multiple KMS servers are required, the preferred architecture is:

```text
             ┌───────────────┐
             │  PostgreSQL   │
             │   Database    │
             └───────┬───────┘
                     │
          ┌──────────┴──────────┐
          │                     │
          ▼                     ▼
   ┌──────────────┐      ┌──────────────┐
   │ KMS Server A │      │ KMS Server B │
   └──────────────┘      └──────────────┘
```

This is preferable to allowing independent JSON databases to become competing authorities.

If peer synchronization remains in the system, it must have:

* Revision numbers
* Timestamps
* Tombstones
* Conflict handling
* Deterministic merge rules
* Duplicate prevention
* Tests using separate real server processes

Screen/video data should never be synchronized through the database.

---

# 44. Audit Logging

Security-sensitive actions should be audited.

Examples:

```text
User created
User disabled
Device registered
Device assigned
Device transferred
Device revoked
Student enrolled
Student removed
Faculty assigned
Class created
Class deleted
Exam started
Exam ended
Login denied
Device mismatch
Unauthorized screen request
```

Audit records should include appropriate information such as:

```text
Timestamp
Actor
Action
Target
Result
Reason
Device
Session
```

Audit logs should not contain plaintext passwords or sensitive credentials.

---

# 45. Administrative Device Inventory

The Admin console should provide a device inventory similar to:

| Device    | UUID     | Hostname  | MAC       | OS      | Status  | Assigned User |
| --------- | -------- | --------- | --------- | ------- | ------- | ------------- |
| LAB-PC-01 | UUID-001 | LAB-PC-01 | AA:BB:... | Windows | Active  | Rahul         |
| LAB-PC-02 | UUID-002 | LAB-PC-02 | AA:BB:... | Windows | Active  | Priya         |
| LAB-PC-03 | UUID-003 | LAB-PC-03 | AA:BB:... | macOS   | Pending | —             |

This provides administrators with a physical-lab view of the deployment.

---

# 46. Student Dashboard

A student dashboard should show only information relevant to that student.

Possible information:

```text
Student Name
Register Number
Class
Assigned Device
Exam
Exam Status
Connection Status
```

Students must not be able to change:

```text
Device assignment
Class assignment
Role
Exam authorization
```

---

# 47. Faculty Dashboard

Faculty should see only their authorized classes.

Example:

```text
Faculty:
    Dr. Kumar

Assigned Classes:

    CSE-A
    CSE-B
```

Selecting:

```text
CSE-A
```

should show only students belonging to CSE-A.

---

# 48. Monitoring Dashboard

The faculty monitoring dashboard can display:

```text
Student
Register Number
Device
Online/Offline
Last Heartbeat
Screen Preview
Exam Status
```

Example:

```text
┌────────────────────────────────────────────┐
│ CSE-A — Data Structures Examination        │
├────────────────────────────────────────────┤
│ Rahul     LAB-PC-01   ONLINE   [SCREEN]    │
│ Priya     LAB-PC-02   ONLINE   [SCREEN]    │
│ Arjun     LAB-PC-03   OFFLINE  [LAST]      │
│ Meena     LAB-PC-04   ONLINE   [SCREEN]    │
└────────────────────────────────────────────┘
```

---

# 49. Security Boundaries

The following rule must always be maintained:

```text
Console ≠ Authority
Agent   ≠ Authority
Client  ≠ Authority

Server = Authorization Authority
Database = Persistent Source of Truth
```

Clients request operations.

The server decides whether those operations are permitted.

---

# 50. Example End-to-End Workflow

## Step 1 — Install Agent

Install KMS Agent on:

```text
LAB-PC-01
```

Agent detects:

```text
Hostname:
LAB-PC-01

MAC:
AA:BB:CC:DD:EE:01

Device UUID:
UUID-001
```

---

## Step 2 — Registration

Agent contacts KMS Server.

Server creates:

```text
Device UUID:
UUID-001

Status:
PENDING
```

---

## Step 3 — Administrator Assignment

Admin opens:

```text
Devices
```

and assigns:

```text
Rahul
```

to:

```text
LAB-PC-01
```

---

## Step 4 — Class Assignment

Admin creates:

```text
CSE-A
```

and assigns:

```text
Faculty:
Dr. Kumar
```

Students:

```text
Rahul
Priya
Arjun
...
```

---

## Step 5 — Examination

Admin starts:

```text
Data Structures End-Semester Examination
```

for:

```text
CSE-A
```

---

## Step 6 — Student Login

Rahul logs into LAB-PC-01.

Server verifies:

```text
Account active             ✓
Device registered          ✓
Device active              ✓
Device assigned to Rahul   ✓
Rahul is Student           ✓
Rahul belongs to CSE-A     ✓
Exam is active             ✓
```

Result:

```text
ALLOW
```

---

## Step 7 — Unauthorized Machine

Rahul attempts to log in from:

```text
LAB-PC-20
```

Server verifies:

```text
Account active             ✓
Device registered          ✓
Device assigned to Rahul   ✗
```

Result:

```text
DENY

DEVICE_MISMATCH
```

---

## Step 8 — Device Transfer

Admin transfers Rahul to:

```text
LAB-PC-20
```

Now:

```text
LAB-PC-01 → Rahul   ❌
LAB-PC-20 → Rahul   ✅
```

This is the fundamental device authorization test.

---

# 51. Repository Structure

The repository is organized into major components similar to:

```text
KMS/
│
├── apps/
│   ├── kms-server/
│   ├── kms-console/
│   └── kms-agent/
│
├── core/
│   ├── authentication/
│   ├── sessions/
│   ├── devices/
│   └── ...
│
├── database/
│   ├── include/
│   ├── src/
│   └── migrations/
│
├── platform/
│   ├── windows/
│   ├── macos/
│   └── linux/
│
├── tests/
│
├── CMakeLists.txt
│
└── README.md
```

Actual directory names may evolve as implementation progresses.

---

# 52. Build Requirements

Recommended development environment:

* CMake
* C++ compiler with C++17/C++20 support as required by the project
* Git
* Platform-specific development SDKs
* Windows SDK for Windows builds
* Xcode/Apple SDKs for macOS builds
* Linux development toolchain for Linux builds

For production PostgreSQL deployment:

* PostgreSQL Server
* PostgreSQL client/development libraries

---

# 53. Build & Execution

From the repository root:

```bash
# Clean previous build directory if necessary
rm -rf build

# Configure with CMake (specify PostgreSQL paths if not in default system paths)
cmake -S . -B build \
    -DCMAKE_BUILD_TYPE=Release \
    -DPostgreSQL_ROOT=/opt/homebrew/opt/postgresql@14

# Build all targets in parallel
cmake --build build -j8
```

Targets built:
```text
kms_core            - Core domain, crypto, networking, types & JSON serialization
kms_platform        - Platform abstractions (Win32, macOS, Linux X11/GTK)
kms_database        - Dual-storage engine (PostgreSQL 14 client + JSON fallback)
kms-server          - Headless REST/WebSocket server & coordinator
kms-agent           - Lab PC background monitoring agent
kms-console         - Desktop management GUI
kms-certgen         - TLS certificate generator for local pilots
kms_unit_tests      - Full automated test suite (32 suites)
```

---

# 54. Testing

Run the complete test suite directly:

```bash
# Run all 32 suites with full logging
./build/tests/kms_unit_tests

# List all available test suites
./build/tests/kms_unit_tests --list-suites

# Run a specific suite (e.g., Phase 1 stability tests)
./build/tests/kms_unit_tests --suite=phase1stability

# Run through CTest
ctest --test-dir build --output-on-failure
```

---

# 54.1 Database Initialization & Migrations (PostgreSQL 14)

KMS supports an offline JSON file database for zero-dependency standalone pilots, and PostgreSQL 14+ for production lab deployments.

To initialize a PostgreSQL database for KMS:

```bash
# 1. Connect to PostgreSQL and create database
psql -U postgres -h 127.0.0.1 -c "CREATE DATABASE kms_db;"

# 2. Apply migrations in sequential order
psql -U postgres -h 127.0.0.1 -d kms_db -f database/migrations/001_initial_schema.sql
psql -U postgres -h 127.0.0.1 -d kms_db -f database/migrations/002_soft_delete_unique_partial_indexes.sql
psql -U postgres -h 127.0.0.1 -d kms_db -f database/migrations/003_repair_missing_schema_objects.sql

# 3. Apply initial seed data (admin, courses, classes)
psql -U postgres -h 127.0.0.1 -d kms_db -f database/seeds/001_seed_initial_data.sql
```

The database configuration can be customized via environment variables:
```bash
export KMS_DB_HOST="127.0.0.1"
export KMS_DB_PORT="5432"
export KMS_DB_NAME="kms_db"
export KMS_DB_USER="postgres"
export KMS_DB_PASSWORD="your_password"
```

---

# 54.2 Phase 1 Core Stability Workflows

### CSV Roster Import
* **Endpoint:** `POST /api/v1/classes/:id/roster/import`
* **Supported Payload:** JSON body containing `csv` or `csvData` field, or direct `text/csv` raw body.
* **Header Support:** Flexible multi-column header detection (`Register No`, `Roll No`, `Name`, `Email`, `studentId`).
* **Authorization:** Faculty accounts may only import rosters for classes they own (`assignedFacultyId == requestingUserId`). Unauthorized attempts return `403 Forbidden`. Non-existent classes return `404 Not Found`. Empty or whitespace payloads return `400 Bad Request`.

### Password Initialization & Forced Rotation
* **Temporary Passwords:** Accounts created without an explicit password or via bulk CSV import automatically have `mustChangePassword = true`.
* **API Enforcement:** Users with `mustChangePassword = true` cannot access protected API endpoints (`/api/v1/classes`, `/devices`, etc.) and receive `403 Forbidden` (`FORCED_PASSWORD_CHANGE_REQUIRED`). They are restricted to `/api/v1/auth/change-password`, `/auth/logout`, and `/auth/me`.
* **Session Invalidation:** Rotating a password via `/api/v1/auth/change-password` invalidates all prior sessions for that user. The user must re-authenticate with their new permanent password.
* **Console GUI:** If forced password change is dismissed or cancelled on the console, the user is logged out immediately and returned to the login screen.

### Session Expiry Handling
* **Callback Dispatch:** When `KmsApiClient` encounters an HTTP 401 response on any token-bearing request, it immediately fires the `SessionExpiredCallback`.
* **Telemetry Guard:** `FrameRefreshManager` stops ongoing worker fetches and drains pending request queues upon 401, preventing retry storms.
* **GUI Navigation:** Native consoles (Windows, Linux, macOS) capture the session expiration event, clear local authentication state, and return cleanly to the login prompt.

---

# 55. Integration Testing

Integration tests should use real server components.

Important scenarios include:

### Device authorization

```text
Create student
Assign Device A
Login Device A → PASS
Login Device B → FAIL
Transfer to Device B
Login Device A → FAIL
Login Device B → PASS
```

### Class ownership

```text
Faculty A → Class A → PASS
Faculty A → Class B → FAIL
Faculty B → Class B → PASS
```

### Student class assignment

```text
Student → Class A → PASS
Student → Class B → CONFLICT
```

---

# 56. Restart Recovery

The server must survive:

```text
Server shutdown
      ↓
Server restart
      ↓
Database reload
      ↓
Agents reconnect
      ↓
Sessions recover according to policy
```

State must not disappear simply because the server process restarted.

Reconnect logic must not cause crashes or use-after-free/pure-virtual lifecycle errors.

---

# 57. 60-Computer Validation

The intended examination deployment should eventually be tested with approximately:

```text
60 student machines
+
1 or more faculty consoles
+
1 KMS server
```

Testing should include:

* 60 simultaneous agents
* Heartbeats
* Screen capture
* Screen transport
* Authentication
* Device authorization
* Session management
* Reconnects
* Server restart
* Network interruption
* Database persistence
* Faculty monitoring
* CPU usage
* RAM usage
* Network bandwidth
* Screen latency
* Long-running stability

---

# 58. Three-Hour Examination Validation

A realistic exam-day test should run for approximately:

```text
3 hours
```

without:

* Memory leaks
* Agent crashes
* Server crashes
* Console crashes
* Authentication failures
* Unauthorized access
* Screen-monitoring degradation
* Database corruption
* Session-state corruption

---

# 59. Performance Goals

The platform should be designed for:

```text
~60 student agents
```

with:

* Stable heartbeats
* Continuous monitoring
* Low-latency screen updates
* Controlled bandwidth
* Predictable CPU usage
* Predictable memory usage
* Fast authorization
* Reliable reconnect behavior

Performance must be measured rather than assumed.

---

# 60. Current Implementation Status

The project already contains significant infrastructure.

Implemented foundations include:

* KMS Server
* KMS Console
* KMS Agent
* User authentication infrastructure
* Device UUID infrastructure
* Hostname collection
* MAC collection
* Device registration
* Device authentication token infrastructure
* Heartbeat
* LAN discovery infrastructure
* Windows screen capture
* macOS ScreenCaptureKit capture
* QOI frame compression
* Authenticated screen-frame upload
* Server latest-frame caching
* Console frame refresh
* WebSocket server infrastructure
* Class/session infrastructure
* Integration-test infrastructure
* 60-device test infrastructure

These components form the foundation of the final platform.

---

# 61. Remaining Production-Hardening Work

The following items must be completed and verified before declaring the platform production-ready:

## Critical

* Complete user ↔ device authorization
* Enforce device mismatch on the server
* Complete device assignment/transfer/revocation
* Enforce one-student/one-active-device policy
* Enforce one-student/one-active-class policy
* Enforce faculty class ownership
* Fix client/server class-assignment API mismatch
* Make class/student state transactional
* Fix server restart/reconnect lifecycle crash
* Complete screen access authorization
* Implement production HTTPS/WSS
* Complete PostgreSQL runtime integration
* Complete real live-video/WebRTC transport if continuous video is required

## Important

* Automatic LAN discovery as primary deployment
* Robust bulk import
* Device replacement workflow
* OS-reinstallation workflow
* Duplicate device detection
* Structured API errors
* Audit logging
* Server-authoritative exam time
* Duplicate session prevention
* Offline grace policy
* Multi-server consistency if multiple servers are required

## Validation

* Real LAN test
* 60-machine test
* Three-hour stability test
* Server restart test
* Network failure test
* Device mismatch test
* Unauthorized screen access test
* Database integrity test
* Cross-platform test

---

# 62. Production Deployment Model

Recommended production topology:

```text
                    UNIVERSITY LAN
                         │
                         │
                ┌────────▼────────┐
                │   KMS SERVER    │
                │                 │
                │ HTTPS / WSS     │
                │ Auth            │
                │ Authorization   │
                │ Sessions        │
                │ Monitoring      │
                └────────┬────────┘
                         │
                    PostgreSQL
                         │
        ┌────────────────┼────────────────┐
        │                │                │
        ▼                ▼                ▼
    LAB-PC-01        LAB-PC-02        LAB-PC-03
     Agent             Agent            Agent
        │                │                │
        └────────────────┼────────────────┘
                         │
                    Faculty Console
```

---

# 63. Important Security Rules

Never use any of the following as the sole security mechanism:

```text
MAC address
Hostname
Student ID
Registration number
Class ID
Client-provided role
Client-provided device ID
Local computer time
```

These values may be useful as metadata or lookup information, but authorization must be based on server-controlled identity and credentials.

---

# 64. What "Same Network" Means

Being connected to the same Wi-Fi/LAN does **not** mean a machine is authorized.

Correct model:

```text
Same LAN
   ↓
Can communicate with KMS Server
   ↓
Authenticate
   ↓
Device verified
   ↓
User verified
   ↓
Assignment verified
   ↓
Exam/session verified
   ↓
Authorized
```

Incorrect model:

```text
Same Wi-Fi
   ↓
Automatically trusted
```

---

# 65. Why MAC Address Is Not the Database Connection

MAC addresses identify network interfaces.

They should not be used as the mechanism for synchronizing databases.

Correct architecture:

```text
Agent
  ↓
KMS Server
  ↓
PostgreSQL
```

If multiple servers are required:

```text
KMS Server A ─┐
              ├── PostgreSQL
KMS Server B ─┘
```

The MAC address remains device metadata.

---

# 66. Administrative Principle

The administrator should manage:

```text
People
Classes
Devices
Assignments
Exams
```

The agent should automatically report:

```text
Device UUID
Hostname
MAC
OS
Heartbeat
Screen
Connection state
```

This minimizes manual configuration and reduces configuration mistakes.

---

# 67. Final Intended Workflow

The complete university workflow is:

```text
1. Install KMS Agent on laboratory PCs
                ↓
2. Agents discover KMS Server
                ↓
3. Agents register devices
                ↓
4. Admin sees pending devices
                ↓
5. Admin creates student/faculty accounts
                ↓
6. Admin assigns physical devices
                ↓
7. Admin creates classes
                ↓
8. Admin assigns faculty
                ↓
9. Admin assigns students
                ↓
10. Admin verifies device assignments
                ↓
11. Admin creates examination session
                ↓
12. Students authenticate
                ↓
13. Server validates user + device + class + session
                ↓
14. Authorized students enter exam
                ↓
15. Faculty authenticates
                ↓
16. Faculty sees assigned class
                ↓
17. Faculty monitors authorized students
                ↓
18. Agents continuously send health/monitoring data
                ↓
19. Exam ends
                ↓
20. Session closes and access is revoked
```

---

# 68. Core Acceptance Test

The following test is mandatory for the device-assignment requirement.

### Initial state

```text
Student:
    Rahul

Class:
    CSE-A

Device:
    LAB-PC-01
```

### Test 1

```text
Rahul → LAB-PC-01
```

Expected:

```text
PASS
```

### Test 2

```text
Rahul → LAB-PC-02
```

Expected:

```text
FAIL
DEVICE_MISMATCH
```

### Test 3

Administrator transfers Rahul:

```text
LAB-PC-01 → LAB-PC-02
```

### Test 4

```text
Rahul → LAB-PC-01
```

Expected:

```text
FAIL
```

### Test 5

```text
Rahul → LAB-PC-02
```

Expected:

```text
PASS
```

This test must be performed against:

```text
Real KMS Server
+
Real database
+
Real KMS Agent
+
Real device identity
```

Client-side simulation is not sufficient.

---

# 69. Definition of Done

KMS should only be declared production-ready when all of the following are true:

```text
[ ] Users can be created
[ ] Devices can automatically register
[ ] Devices can be assigned
[ ] Device authorization works
[ ] Unauthorized devices are rejected
[ ] Device transfer works
[ ] Device revocation works
[ ] Students can be assigned to classes
[ ] Students cannot silently belong to multiple classes
[ ] Faculty can be assigned to classes
[ ] Faculty ownership is enforced
[ ] Class deletion cleans up assignments
[ ] Student disablement revokes access
[ ] Exam sessions work
[ ] Duplicate logins are controlled
[ ] Server time is authoritative
[ ] Offline policy is enforced
[ ] Screen access is authorization-controlled
[ ] Screen monitoring works
[ ] Live video works if required
[ ] PostgreSQL is authoritative
[ ] HTTPS/WSS is enabled
[ ] Audit logging works
[ ] Server restart recovery works
[ ] Agent reconnect works
[ ] LAN discovery works
[ ] API contracts are consistent
[ ] Bulk import is atomic
[ ] 60-machine testing passes
[ ] Three-hour stability test passes
[ ] Windows validation passes
[ ] macOS validation passes
[ ] Linux validation passes
[ ] Security testing passes
```

---

# 70. Final Architecture Principle

The most important design rule of KMS is:

```text
                    ┌──────────────┐
                    │    USER      │
                    └──────┬───────┘
                           │
                           ▼
                    ┌──────────────┐
                    │ AUTHENTICATE │
                    └──────┬───────┘
                           │
                           ▼
                    ┌──────────────┐
                    │    DEVICE    │
                    │   VERIFY     │
                    └──────┬───────┘
                           │
                           ▼
                    ┌──────────────┐
                    │     ROLE     │
                    └──────┬───────┘
                           │
                           ▼
                    ┌──────────────┐
                    │    CLASS     │
                    │   VERIFY     │
                    └──────┬───────┘
                           │
                           ▼
                    ┌──────────────┐
                    │ EXAM SESSION │
                    │    VERIFY    │
                    └──────┬───────┘
                           │
                           ▼
                    ┌──────────────┐
                    │   ACTION     │
                    │   AUTHORIZE  │
                    └──────┬───────┘
                           │
                     ┌─────┴─────┐
                     ▼           ▼
                   ALLOW        DENY
```

KMS is not simply a screen-sharing application.

It is an **identity-aware, device-aware, class-aware, examination-aware monitoring platform**.

The ultimate objective is to ensure that:

> **The correct student uses the correct authorized physical machine, belongs to the correct class, participates in the correct examination session, and can access only the resources permitted to that student. Faculty can monitor only the students and classes they are authorized to monitor. Administrators retain centralized control over users, devices, classes, examinations, and system state.**

---

# 71. Project Status

KMS is currently in the **implementation and production-hardening phase**.

The core platform infrastructure is substantially implemented, but final production readiness requires completion and verification of the authorization, device-binding, database, security, live-monitoring, recovery, and large-scale examination validation requirements described above.

Do not mark the project as production-ready solely because the applications compile or the UI functions.

Production readiness requires successful validation using the real server, database, agents, physical devices, examination workflow, and expected laboratory scale.
