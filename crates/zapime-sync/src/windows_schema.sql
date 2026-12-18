-- SPDX-License-Identifier: GPL-3.0-only
CREATE TABLE w8_binding(
    account TEXT PRIMARY KEY, key_id TEXT NOT NULL, fingerprint TEXT NOT NULL
);
CREATE TABLE w8_cursors(
    kind INTEGER PRIMARY KEY CHECK(kind IN (1,3,4,5)),
    ordinal INTEGER NOT NULL CHECK(ordinal>=0),
    last_revision INTEGER NOT NULL CHECK(last_revision>=0),
    ready INTEGER NOT NULL CHECK(ready IN (0,1))
);
INSERT INTO w8_cursors VALUES (1,0,0,0),(3,0,0,0),(4,0,0,0),(5,0,0,0);
CREATE TABLE w8_control(suppress INTEGER NOT NULL CHECK(suppress IN (0,1)));
INSERT INTO w8_control VALUES (0);
CREATE TABLE w8_pending(
    id TEXT PRIMARY KEY, kind INTEGER NOT NULL CHECK(kind IN (1,3,4,5)),
    local_revision INTEGER NOT NULL CHECK(local_revision>0),
    deleted INTEGER NOT NULL CHECK(deleted IN (0,1)),
    content TEXT NOT NULL
);
CREATE INDEX w8_pending_kind ON w8_pending(kind,local_revision,id);
CREATE TABLE w8_staged(
    operation_id TEXT PRIMARY KEY, record_id TEXT NOT NULL, kind INTEGER NOT NULL CHECK(kind IN (1,3,4,5)),
    device_id TEXT NOT NULL, local_revision INTEGER NOT NULL CHECK(local_revision>0),
    snapshot TEXT NOT NULL, wire BLOB NOT NULL,
    ack_revision INTEGER UNIQUE CHECK(ack_revision>0),
    superseded_revision INTEGER CHECK(superseded_revision>0),
    CHECK(ack_revision IS NULL OR superseded_revision IS NULL)
);
CREATE UNIQUE INDEX w8_active_record ON w8_staged(record_id)
    WHERE ack_revision IS NULL AND superseded_revision IS NULL;
CREATE UNIQUE INDEX w8_active_kind ON w8_staged(kind)
    WHERE ack_revision IS NULL AND superseded_revision IS NULL;
CREATE TABLE w8_known(
    id TEXT PRIMARY KEY, kind INTEGER NOT NULL CHECK(kind IN (1,3,4,5)),
    revision INTEGER NOT NULL UNIQUE CHECK(revision>0),
    body TEXT NOT NULL
);
CREATE TABLE w8_received(
    operation_id TEXT PRIMARY KEY,
    revision INTEGER NOT NULL UNIQUE CHECK(revision>0),
    kind INTEGER NOT NULL CHECK(kind IN (1,3,4,5))
);
CREATE TABLE w8_conflicts(
    id TEXT PRIMARY KEY, kind INTEGER NOT NULL CHECK(kind IN (1,3,4,5)),
    local_id TEXT NOT NULL, version INTEGER NOT NULL CHECK(version>0),
    local_snapshot TEXT NOT NULL, remote_snapshot TEXT NOT NULL,
    remote_revision INTEGER NOT NULL CHECK(remote_revision>0), remote_device_id TEXT NOT NULL
);
CREATE INDEX w8_conflict_local ON w8_conflicts(local_id);
CREATE INDEX w8_conflict_kind ON w8_conflicts(kind,id);
CREATE TABLE w8_pull_versions(
    id TEXT PRIMARY KEY, revision INTEGER NOT NULL UNIQUE CHECK(revision>0),
    kind INTEGER NOT NULL CHECK(kind IN (1,3,4,5))
);
CREATE TABLE w8_learning_shadows(id TEXT PRIMARY KEY);
