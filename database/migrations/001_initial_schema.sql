-- =====================================================================
-- KMS (Karunya Monitoring System) - Initial Database Schema Migration
-- Target: PostgreSQL 16 (Offline Local Database)
-- =====================================================================

CREATE EXTENSION IF NOT EXISTS "uuid-ossp";

-- 1. Roles & Users Table
CREATE TABLE IF NOT EXISTS roles (
    role_name VARCHAR(32) PRIMARY KEY,
    description TEXT
);

INSERT INTO roles (role_name, description) VALUES
    ('Admin', 'System Administrator with full lab & access configuration privileges'),
    ('Faculty', 'Instructor with lab monitoring, screen broadcast, and PC restriction privileges'),
    ('Student', 'Lab participant with read-only profile and session status access')
ON CONFLICT (role_name) DO NOTHING;

CREATE TABLE IF NOT EXISTS users (
    user_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    username VARCHAR(64) UNIQUE NOT NULL,
    password_hash VARCHAR(255) NOT NULL, -- Argon2id hash ($argon2id$v=19$m=65536,t=3,p=4$...)
    full_name VARCHAR(128) NOT NULL,
    email VARCHAR(128) UNIQUE,
    role VARCHAR(32) NOT NULL REFERENCES roles(role_name),
    assigned_device_id VARCHAR(64),
    is_active BOOLEAN NOT NULL DEFAULT TRUE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- 2. Faculty & Student Profiles
CREATE TABLE IF NOT EXISTS faculty (
    faculty_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    user_id UUID UNIQUE NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    department VARCHAR(64) NOT NULL,
    employee_id VARCHAR(32) UNIQUE NOT NULL
);

CREATE TABLE IF NOT EXISTS students (
    student_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    user_id UUID UNIQUE NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    registration_number VARCHAR(32) UNIQUE NOT NULL,
    department VARCHAR(64) NOT NULL,
    semester INT NOT NULL
);

-- 3. Academic Structure: Classes & Sections
CREATE TABLE IF NOT EXISTS classes (
    class_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    course_code VARCHAR(32) NOT NULL,
    course_name VARCHAR(128) NOT NULL,
    academic_year VARCHAR(16) NOT NULL,
    semester INT NOT NULL
);

-- 3b. Device Assignments (Physical Account-Device Binding)
CREATE TABLE IF NOT EXISTS device_assignments (
    assignment_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    device_id VARCHAR(64) NOT NULL,
    user_id UUID NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    assigned_by VARCHAR(64),
    assigned_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    unassigned_at TIMESTAMPTZ,
    is_active BOOLEAN NOT NULL DEFAULT TRUE
);

CREATE TABLE IF NOT EXISTS sections (
    section_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    class_id UUID NOT NULL REFERENCES classes(class_id) ON DELETE CASCADE,
    section_name VARCHAR(32) NOT NULL,
    lab_room VARCHAR(64) NOT NULL
);

CREATE TABLE IF NOT EXISTS faculty_classes (
    id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    faculty_id UUID NOT NULL REFERENCES faculty(faculty_id) ON DELETE CASCADE,
    class_id UUID NOT NULL REFERENCES classes(class_id) ON DELETE CASCADE,
    section_id UUID REFERENCES sections(section_id) ON DELETE SET NULL,
    UNIQUE(faculty_id, class_id, section_id)
);

CREATE TABLE IF NOT EXISTS student_classes (
    id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    student_id UUID NOT NULL REFERENCES students(student_id) ON DELETE CASCADE,
    class_id UUID NOT NULL REFERENCES classes(class_id) ON DELETE CASCADE,
    section_id UUID REFERENCES sections(section_id) ON DELETE SET NULL,
    seat_number VARCHAR(16),
    UNIQUE(student_id, class_id, section_id)
);

-- 4. Device Management
CREATE TABLE IF NOT EXISTS devices (
    device_id VARCHAR(64) PRIMARY KEY, -- Permanent KMS Device UUID
    hostname VARCHAR(128) NOT NULL,
    mac_addresses TEXT[] NOT NULL DEFAULT '{}',
    current_ip VARCHAR(64),
    os_type VARCHAR(32) NOT NULL,
    os_version VARCHAR(128),
    cpu_architecture VARCHAR(32),
    agent_version VARCHAR(32),
    status VARCHAR(32) NOT NULL DEFAULT 'PENDING_APPROVAL',
    assigned_user_id UUID REFERENCES users(user_id) ON DELETE SET NULL,
    assigned_user_role VARCHAR(32),
    auth_token VARCHAR(255),
    lab_room VARCHAR(64),
    assigned_seat VARCHAR(16),
    public_key_pem TEXT,
    last_seen TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- 5. Monitoring Sessions & Policies
CREATE TABLE IF NOT EXISTS monitoring_sessions (
    session_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    session_title VARCHAR(128) NOT NULL,
    class_id UUID NOT NULL REFERENCES classes(class_id),
    section_id UUID REFERENCES sections(section_id),
    faculty_id UUID NOT NULL REFERENCES faculty(faculty_id),
    status VARCHAR(32) NOT NULL DEFAULT 'SCHEDULED',
    policy_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    start_time TIMESTAMPTZ,
    end_time TIMESTAMPTZ,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS session_participants (
    id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    session_id UUID NOT NULL REFERENCES monitoring_sessions(session_id) ON DELETE CASCADE,
    student_id UUID NOT NULL REFERENCES students(student_id),
    device_id VARCHAR(64) NOT NULL REFERENCES devices(device_id),
    status VARCHAR(32) NOT NULL DEFAULT 'ACTIVE',
    joined_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    left_at TIMESTAMPTZ
);

-- 6. Real-time Telemetry and Login Sessions
CREATE TABLE IF NOT EXISTS device_telemetry (
    device_id VARCHAR(64) PRIMARY KEY REFERENCES devices(device_id) ON DELETE CASCADE,
    cpu_usage_pct REAL DEFAULT 0.0,
    memory_usage_mb INT DEFAULT 0,
    is_streaming BOOLEAN DEFAULT FALSE,
    active_process_count INT DEFAULT 0,
    last_heartbeat TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS login_sessions (
    session_token_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    user_id UUID NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    token_hash VARCHAR(255) NOT NULL,
    ip_address VARCHAR(64),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    expires_at TIMESTAMPTZ NOT NULL,
    is_revoked BOOLEAN NOT NULL DEFAULT FALSE
);

-- 7. Tamper-Evident Audit Logging
CREATE TABLE IF NOT EXISTS audit_logs (
    log_id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    timestamp TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    actor_id VARCHAR(64) NOT NULL,
    actor_role VARCHAR(32) NOT NULL,
    target_device_id VARCHAR(64),
    action VARCHAR(64) NOT NULL,
    result VARCHAR(32) NOT NULL,
    details_json JSONB DEFAULT '{}'::jsonb,
    ip_address VARCHAR(64)
);

CREATE INDEX IF NOT EXISTS idx_audit_logs_timestamp ON audit_logs(timestamp DESC);
CREATE INDEX IF NOT EXISTS idx_audit_logs_actor ON audit_logs(actor_id);
CREATE INDEX IF NOT EXISTS idx_devices_status ON devices(status);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_status ON monitoring_sessions(status);
