-- =====================================================================
-- KMS (Karunya Monitoring System) - Seed Data for Fresh PostgreSQL Bootstrap
-- Phase 2 (KMS-D-004): rewritten against database/migrations/001_initial_schema.sql.
-- The previous version inserted into faculty/students/sections tables (and
-- classes.academic_year/semester mismatches) that do not exist and failed.
--
-- Apply order on an empty database:
--   psql -f database/migrations/001_initial_schema.sql
--   psql -f database/migrations/002_soft_delete_unique_partial_indexes.sql
--   psql -f database/seeds/001_seed_initial_data.sql
--
-- Design notes:
-- * Roles are already seeded by migration 001; repeated here idempotently.
-- * NO default users/passwords are seeded (see testNoDefaultCredentials).
--   Create the first administrator via POST /api/v1/auth/setup-admin
--   or KMS_ADMIN_INITIAL_PASSWORD on first start.
-- * Two example lab classes match the documented pilot topology.
-- =====================================================================

-- 1. Roles (idempotent; migration 001 already inserts these)
INSERT INTO roles (role_name, description) VALUES
    ('Admin', 'Full administrative permissions'),
    ('Faculty', 'Classroom monitoring and control permissions'),
    ('Student', 'Lab session participant access')
ON CONFLICT (role_name) DO NOTHING;

-- 2. Example Academic Classes (no faculty/students bound; assign via API)
INSERT INTO classes (class_id, course_code, course_name, section, academic_year, semester, lab_room, schedule_timing, enrolled_student_ids) VALUES
    ('c0000000-0000-0000-0000-000000000001', 'CS3012', 'Operating Systems & Networking Laboratory', 'Section A', '2026-2027', 5, 'Euler Computer Lab (Room 304)', '08:30 AM - 11:00 AM', '{}'),
    ('c0000000-0000-0000-0000-000000000002', 'CS3014', 'Advanced C++ Software Architecture Lab', 'Section B', '2026-2027', 6, 'Turing Lab (Room 201)', '11:30 AM - 02:00 PM', '{}')
ON CONFLICT (class_id) DO NOTHING;
