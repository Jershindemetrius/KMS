-- =====================================================================
-- KMS (Karunya Monitoring System) - Seed Data for Offline Operation
-- =====================================================================

-- 1. Default Roles
INSERT INTO roles (role_name, description) VALUES
    ('Admin', 'Full administrative permissions'),
    ('Faculty', 'Classroom monitoring and control permissions'),
    ('Student', 'Lab session participant access')
ON CONFLICT (role_name) DO NOTHING;

-- 2. Default Administrator (password: admin123)
-- Hash: $argon2id$v=19$m=65536,t=3,p=4$c1945db471fa2889$2d3b2462e742817812ec585cbb819b1604a11f267a030b65f048d08cb52ca70d
INSERT INTO users (user_id, username, password_hash, full_name, email, role, is_active) VALUES
    ('a0000000-0000-0000-0000-000000000001', 'admin', '$argon2id$v=19$m=65536,t=3,p=4$c1945db471fa2889$2d3b2462e742817812ec585cbb819b1604a11f267a030b65f048d08cb52ca70d', 'System Administrator', 'admin@karunya.edu', 'Admin', TRUE)
ON CONFLICT (username) DO NOTHING;

-- 3. Default Faculty (password: faculty123)
INSERT INTO users (user_id, username, password_hash, full_name, email, role, is_active) VALUES
    ('f0000000-0000-0000-0000-000000000001', 'faculty', '$argon2id$v=19$m=65536,t=3,p=4$c1945db471fa2889$1fa7bb7b5bcf41dc1ec9bb03cf774be12bc2c8e312a0f8bfdfc1ea35ff0ab08e', 'Dr. C. Soundararajan', 'soundararajan@karunya.edu', 'Faculty', TRUE)
ON CONFLICT (username) DO NOTHING;

INSERT INTO faculty (faculty_id, user_id, department, employee_id) VALUES
    ('f1000000-0000-0000-0000-000000000001', 'f0000000-0000-0000-0000-000000000001', 'Computer Science & Engineering', 'EMP1042')
ON CONFLICT (employee_id) DO NOTHING;

-- 4. Default Student (password: student123)
INSERT INTO users (user_id, username, password_hash, full_name, email, role, is_active) VALUES
    ('s0000000-0000-0000-0000-000000000001', 'URK20CS101', '$argon2id$v=19$m=65536,t=3,p=4$c1945db471fa2889$84fc476be1c0d45aa4c1944ee2f77e2ff8c0356bf3589b25fb4fe904944d18ec', 'Jersh Abraham', 'urk20cs101@karunya.edu', 'Student', TRUE)
ON CONFLICT (username) DO NOTHING;

INSERT INTO students (student_id, user_id, registration_number, department, semester) VALUES
    ('s1000000-0000-0000-0000-000000000001', 's0000000-0000-0000-0000-000000000001', 'URK20CS101', 'Computer Science & Engineering', 5)
ON CONFLICT (registration_number) DO NOTHING;

-- 5. Default Academic Classes
INSERT INTO classes (class_id, course_code, course_name, academic_year, semester) VALUES
    ('c0000000-0000-0000-0000-000000000001', 'CS3012', 'Operating Systems & Networking Laboratory', '2026-2027', 5),
    ('c0000000-0000-0000-0000-000000000002', 'CS3014', 'Advanced C++ Software Architecture Lab', '2026-2027', 6)
ON CONFLICT (class_id) DO NOTHING;

INSERT INTO sections (section_id, class_id, section_name, lab_room) VALUES
    ('e0000000-0000-0000-0000-000000000001', 'c0000000-0000-0000-0000-000000000001', 'Section A', 'Euler Computer Lab (Room 304)'),
    ('e0000000-0000-0000-0000-000000000002', 'c0000000-0000-0000-0000-000000000002', 'Section B', 'Turing Lab (Room 201)')
ON CONFLICT (section_id) DO NOTHING;
