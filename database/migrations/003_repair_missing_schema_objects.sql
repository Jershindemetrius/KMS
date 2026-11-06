-- =====================================================================
-- KMS (Karunya Monitoring System) - Schema Migration 003
-- Repair: create schema objects present in 001_initial_schema.sql but missing
-- from databases bootstrapped by the embedded runMigrations() v1 path
-- (device_assignments table + lookup indexes). All statements idempotent;
-- safe to apply to fresh and existing databases. Target: PostgreSQL 16.
-- =====================================================================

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

CREATE INDEX IF NOT EXISTS idx_users_reg_no ON users(registration_number);
CREATE INDEX IF NOT EXISTS idx_classes_course_code ON classes(course_code);
CREATE INDEX IF NOT EXISTS idx_classes_faculty ON classes(assigned_faculty_id);
CREATE INDEX IF NOT EXISTS idx_devices_hostname ON devices(hostname);
CREATE INDEX IF NOT EXISTS idx_devices_mac ON devices(mac_address);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_status ON monitoring_sessions(status);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_class ON monitoring_sessions(class_id);
CREATE INDEX IF NOT EXISTS idx_audit_logs_actor ON audit_logs(actor_id);
CREATE INDEX IF NOT EXISTS idx_audit_logs_action ON audit_logs(action);

INSERT INTO schema_migrations (version, name) VALUES (3, '003_repair_missing_schema_objects') ON CONFLICT (version) DO NOTHING;
