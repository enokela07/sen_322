-- Add unique student identifiers for attendance check-in.
-- Safe to apply to databases created before id_number was added to schema.sql.

ALTER TABLE users
    ADD COLUMN IF NOT EXISTS id_number VARCHAR(32);

CREATE UNIQUE INDEX IF NOT EXISTS uq_users_id_number
    ON users (id_number);
