CREATE TABLE users (id TEXT PRIMARY KEY, apple_sub TEXT NOT NULL UNIQUE, policy_version TEXT NOT NULL,
  policy_at INTEGER NOT NULL, created_at INTEGER NOT NULL);
CREATE TABLE sessions (token_hash TEXT PRIMARY KEY, user_id TEXT NOT NULL, last_used INTEGER NOT NULL);
CREATE INDEX sessions_user ON sessions(user_id);
CREATE TABLE teams (id TEXT PRIMARY KEY, name TEXT NOT NULL, change_seq INTEGER NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL);
CREATE TABLE members (team_id TEXT NOT NULL, user_id TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('admin', 'member')), name TEXT NOT NULL, joined_at INTEGER NOT NULL,
  PRIMARY KEY (team_id, user_id));
CREATE INDEX members_user ON members(user_id);
CREATE TABLE requests (team_id TEXT NOT NULL, user_id TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('admin', 'member')), name TEXT NOT NULL, at INTEGER NOT NULL,
  PRIMARY KEY (team_id, user_id));
CREATE INDEX requests_user ON requests(user_id);
CREATE TABLE invites (code_hash TEXT PRIMARY KEY, team_id TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('admin', 'member')), made_by TEXT NOT NULL, made_at INTEGER NOT NULL,
  UNIQUE (team_id, role));
CREATE TABLE records (team_id TEXT NOT NULL, kind TEXT NOT NULL CHECK (kind IN ('keys', 'boats')),
  version INTEGER NOT NULL, body TEXT NOT NULL, PRIMARY KEY (team_id, kind));
CREATE TABLE tags (team_id TEXT NOT NULL, tag_id TEXT NOT NULL, key_gen INTEGER NOT NULL, rekey_to INTEGER,
  rekey_sealed TEXT, last_seen INTEGER, PRIMARY KEY (team_id, tag_id));
CREATE TABLE outings (team_id TEXT NOT NULL, outing_id TEXT NOT NULL, tag_id TEXT NOT NULL,
  blocks INTEGER NOT NULL, bytes INTEGER NOT NULL, uploaded_at INTEGER NOT NULL, uploaded_by TEXT NOT NULL,
  summary TEXT, crew TEXT, crew_version INTEGER NOT NULL DEFAULT 0, deleted INTEGER NOT NULL DEFAULT 0, seq INTEGER NOT NULL, r2_key TEXT NOT NULL,
  PRIMARY KEY (team_id, outing_id));
CREATE INDEX outings_seq ON outings(team_id, seq);
