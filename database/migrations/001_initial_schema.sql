-- =====================================================================
-- KMS (Karunya Monitoring System) - Initial Database Schema Migration
-- Target: PostgreSQL 16 (Authoritative Persistence Engine)
-- =====================================================================

CREATE EXTENSION IF NOT EXISTS "uuid-ossp";

-- Schema Migrations Tracking
CREATE TABLE IF NOT EXISTS schema_migrations (
    version INT PRIMARY KEY,
    name VARCHAR(128) NOT NULL,
    applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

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
    user_id VARCHAR(64) PRIMARY KEY,
    username VARCHAR(64) NOT NULL,
    password_hash VARCHAR(255) NOT NULL,
    full_name VARCHAR(128) NOT NULL,
    email VARCHAR(128),
    role VARCHAR(32) NOT NULL REFERENCES roles(role_name),
    is_active BOOLEAN NOT NULL DEFAULT TRUE,
    registration_number VARCHAR(32),
    employee_id VARCHAR(32),
    department VARCHAR(64),
    mac_address VARCHAR(32),
    ip_or_hostname VARCHAR(128),
    course_coordinator VARCHAR(128),
    assigned_class_id VARCHAR(64),
    assigned_class_name VARCHAR(128),
    assigned_device_id VARCHAR(64),
    must_change_password BOOLEAN NOT NULL DEFAULT FALSE,
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at_ms BIGINT NOT NULL DEFAULT 0,
    deleted BOOLEAN NOT NULL DEFAULT FALSE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_users_role ON users(role);
CREATE INDEX IF NOT EXISTS idx_users_email ON users(email);
CREATE INDEX IF NOT EXISTS idx_users_username ON users(username);
CREATE INDEX IF NOT EXISTS idx_users_reg_no ON users(registration_number);
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;

-- 2. Academic Structure: Classes
CREATE TABLE IF NOT EXISTS classes (
    class_id VARCHAR(64) PRIMARY KEY,
    course_code VARCHAR(32) NOT NULL,
    course_name VARCHAR(128) NOT NULL,
    section VARCHAR(32) NOT NULL DEFAULT 'Section A',
    academic_year VARCHAR(16) NOT NULL DEFAULT '2026-2027',
    semester INT NOT NULL DEFAULT 1,
    assigned_faculty_id VARCHAR(64),
    assigned_faculty_email VARCHAR(128),
    assigned_faculty_name VARCHAR(128),
    lab_room VARCHAR(64) NOT NULL DEFAULT 'Main Lab',
    schedule_timing VARCHAR(64),
    enrolled_student_ids TEXT[] NOT NULL DEFAULT '{}',
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at_ms BIGINT NOT NULL DEFAULT 0,
    deleted BOOLEAN NOT NULL DEFAULT FALSE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_classes_course_code ON classes(course_code);
CREATE INDEX IF NOT EXISTS idx_classes_faculty ON classes(assigned_faculty_id);

-- 3. Device Management
CREATE TABLE IF NOT EXISTS devices (
    device_id VARCHAR(64) PRIMARY KEY,
    device_uuid VARCHAR(64),
    hostname VARCHAR(128) NOT NULL,
    mac_addresses TEXT[] NOT NULL DEFAULT '{}',
    mac_address VARCHAR(32),
    current_ip VARCHAR(64),
    os_type VARCHAR(32) NOT NULL DEFAULT 'Windows',
    platform VARCHAR(32) NOT NULL DEFAULT 'Windows',
    os_version VARCHAR(128),
    cpu_architecture VARCHAR(32),
    agent_version VARCHAR(32),
    status VARCHAR(32) NOT NULL DEFAULT 'PENDING_APPROVAL',
    capabilities_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    last_seen_at_ms BIGINT NOT NULL DEFAULT 0,
    registered_at_ms BIGINT NOT NULL DEFAULT 0,
    assigned_lab VARCHAR(64),
    assigned_seat VARCHAR(16),
    assigned_user_id VARCHAR(64) REFERENCES users(user_id) ON DELETE SET NULL,
    assigned_user_role VARCHAR(32),
    auth_token VARCHAR(255),
    provisioning_secret VARCHAR(255),
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at_ms BIGINT NOT NULL DEFAULT 0,
    deleted BOOLEAN NOT NULL DEFAULT FALSE,
    last_seen TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_devices_status ON devices(status);
CREATE INDEX IF NOT EXISTS idx_devices_hostname ON devices(hostname);
CREATE INDEX IF NOT EXISTS idx_devices_mac ON devices(mac_address);

-- 4. Device Assignments History
CREATE TABLE IF NOT EXISTS device_assignments (
    assignment_id VARCHAR(64) PRIMARY KEY,
    device_id VARCHAR(64) NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
    user_id VARCHAR(64) NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    assigned_by VARCHAR(64),
    assigned_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    unassigned_at TIMESTAMPTZ,
    is_active BOOLEAN NOT NULL DEFAULT TRUE
);

CREATE INDEX IF NOT EXISTS idx_device_assignments_user ON device_assignments(user_id);
CREATE INDEX IF NOT EXISTS idx_device_assignments_device ON device_assignments(device_id);

-- 5. Monitoring Sessions & Policies
CREATE TABLE IF NOT EXISTS monitoring_sessions (
    session_id VARCHAR(64) PRIMARY KEY,
    session_title VARCHAR(128) NOT NULL,
    class_id VARCHAR(64) REFERENCES classes(class_id) ON DELETE SET NULL,
    faculty_id VARCHAR(64) REFERENCES users(user_id) ON DELETE SET NULL,
    status VARCHAR(32) NOT NULL DEFAULT 'SCHEDULED',
    policy_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    start_time_ms BIGINT NOT NULL DEFAULT 0,
    end_time_ms BIGINT NOT NULL DEFAULT 0,
    participants_json JSONB NOT NULL DEFAULT '[]'::jsonb,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_status ON monitoring_sessions(status);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_class ON monitoring_sessions(class_id);

-- 6. Tamper-Evident Audit Logging
CREATE TABLE IF NOT EXISTS audit_logs (
    log_id VARCHAR(64) PRIMARY KEY,
    timestamp_ms BIGINT NOT NULL DEFAULT 0,
    actor_id VARCHAR(64) NOT NULL,
    actor_role VARCHAR(32) NOT NULL,
    target_device_id VARCHAR(64),
    action VARCHAR(64) NOT NULL,
    result VARCHAR(32) NOT NULL,
    details_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    ip_address VARCHAR(64),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_audit_logs_timestamp ON audit_logs(timestamp_ms DESC);
CREATE INDEX IF NOT EXISTS idx_audit_logs_actor ON audit_logs(actor_id);
CREATE INDEX IF NOT EXISTS idx_audit_logs_action ON audit_logs(action);

-- 7. System Metadata & Version Tracking
CREATE TABLE IF NOT EXISTS kms_metadata (
    meta_key VARCHAR(64) PRIMARY KEY,
    meta_value TEXT NOT NULL,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

INSERT INTO schema_migrations (version, name) VALUES (1, '001_initial_schema') ON CONFLICT (version) DO NOTHING;
