-- =====================================================================
-- KMS (Karunya Monitoring System) - Schema Migration 002
-- Soft-delete partial unique indexes on users (username & email)
-- Target: PostgreSQL 16
-- =====================================================================

ALTER TABLE users DROP CONSTRAINT IF EXISTS users_username_key;
ALTER TABLE users DROP CONSTRAINT IF EXISTS users_email_key;
DROP INDEX IF EXISTS idx_users_username_active;
DROP INDEX IF EXISTS idx_users_email_active;
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;

INSERT INTO schema_migrations (version, name) VALUES (2, '002_soft_delete_unique_partial_indexes') ON CONFLICT (version) DO NOTHING;
