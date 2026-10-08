# KMS Exam Sessions & Monitoring Workflow Specification

## 1. Exam Session Lifecycle

An Exam Session coordinates the real-time monitoring and security policy enforcement for an academic class during an examination window:

```
               ┌───────────┐
               │ SCHEDULED │
               └─────┬─────┘
                     │ (Faculty opens session)
                     ▼
               ┌───────────┐
               │   READY   │
               └─────┬─────┘
                     │ (Faculty starts exam)
                     ▼
  ┌───────────►┌───────────┐◄──────────┐
  │(Resume)    │  RUNNING  │           │ (Unpause)
  │            └─────┬─────┘           │
  │                  │                 │
  │            (Pause Exam)            │
  │                  ▼                 │
  └────────────┌───────────┐───────────┘
               │  PAUSED   │
               └─────┬─────┘
                     │ (Faculty ends exam)
                     ▼
               ┌───────────┐
               │   ENDED   │
               └───────────┘
```

---

## 2. Participant Binding & Session State

When a Faculty starts an exam session:
1. The server loads the class roster (`enrolledStudentIds`).
2. For each enrolled student, the server checks the Device Registry for their active workstation binding (`dev.currentUserId == student.userId`).
3. Only authorized student devices are registered as active participants in the `MonitoringSession`.
4. The server broadcasts a `session.start` command over the persistent WebSocket control channel to all participating student agents.
5. Student agents activate their screen capture pipeline and initiate WebRTC negotiation.

---

## 3. Remote Security Controls & Lab Policies

During an active exam session, faculty can dispatch synchronized lab commands:
- **Lock All Screens (`POST /api/v1/remote/lock-all`)**: Displays an exam blackout/lock overlay on student workstations.
- **Unlock Screens (`POST /api/v1/remote/unlock-all`)**: Restores workstation desktop access.
- **Broadcast Announcement (`POST /api/v1/remote/broadcast`)**: Dispatches a high-priority banner modal to all student displays.
- **Launch Exam Portal URL (`POST /api/v1/remote/open-url`)**: Automatically opens the secure exam URL in the default browser.
- **Power Controls (`POST /api/v1/remote/power`)**: Controlled reboot or logoff upon exam completion.
