// SPDX-License-Identifier: GPL-3.0-only
//! Shared access to the existing Windows library. Sync uses its own connection.
use rusqlite::{Connection, TransactionBehavior};
use std::{path::Path, time::Duration};

const APPLICATION_ID: i64 = 0x5a_41_50_57;
const SCHEMA: &str = "
    CREATE TABLE library_state(version INTEGER NOT NULL CHECK(version >= 0));
    INSERT INTO library_state VALUES (0);
    CREATE TABLE library_records (
        id TEXT PRIMARY KEY, rev INTEGER NOT NULL,
        kind TEXT NOT NULL CHECK(kind IN ('word','clip','favorite')),
        text TEXT NOT NULL, code TEXT NOT NULL DEFAULT '', spelling TEXT NOT NULL DEFAULT '',
        learned INTEGER NOT NULL DEFAULT 0, pinned INTEGER NOT NULL DEFAULT 0,
        expires INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL, used INTEGER NOT NULL DEFAULT 0,
        origin TEXT NOT NULL DEFAULT ''
    );
    CREATE INDEX library_category ON library_records(kind,pinned DESC,created DESC,id);
    CREATE INDEX library_recent ON library_records(kind,used DESC,id);
    CREATE INDEX library_expiry ON library_records(expires) WHERE expires > 0;
    CREATE UNIQUE INDEX library_word ON library_records(code,text) WHERE kind='word';
    CREATE UNIQUE INDEX library_top ON library_records(code) WHERE kind='word' AND pinned=1;
    CREATE UNIQUE INDEX library_origin ON library_records(origin) WHERE kind='favorite';";
const LEARNING_COLUMNS: &str = "
    ALTER TABLE library_records ADD COLUMN confirmations INTEGER NOT NULL DEFAULT 0 CHECK(confirmations >= 0);
    ALTER TABLE library_records ADD COLUMN confirmed INTEGER NOT NULL DEFAULT 0 CHECK(confirmed >= 0);";
// Additive v1 table: old Windows builds continue to use their original tables.
const SNIPPETS: &str = "
    CREATE TABLE library_snippets (
        id TEXT PRIMARY KEY, rev INTEGER NOT NULL,
        kind TEXT NOT NULL DEFAULT 'snippet' CHECK(kind='snippet'),
        text TEXT NOT NULL, code TEXT NOT NULL DEFAULT '', spelling TEXT NOT NULL DEFAULT '',
        learned INTEGER NOT NULL DEFAULT 0 CHECK(learned=0), pinned INTEGER NOT NULL DEFAULT 0 CHECK(pinned=0),
        expires INTEGER NOT NULL DEFAULT 0 CHECK(expires=0), created INTEGER NOT NULL, used INTEGER NOT NULL DEFAULT 0,
        origin TEXT NOT NULL DEFAULT '', confirmations INTEGER NOT NULL DEFAULT 0, confirmed INTEGER NOT NULL DEFAULT 0
    );
    CREATE INDEX library_snippet_code ON library_snippets(code) WHERE code<>'';
    CREATE INDEX library_snippet_created ON library_snippets(created DESC,id);";

fn identity(db: &Connection) -> rusqlite::Result<(i64, i64)> {
    Ok((
        db.pragma_query_value(None, "application_id", |r| r.get(0))?,
        db.pragma_query_value(None, "user_version", |r| r.get(0))?,
    ))
}
fn learning_columns(db: &Connection) -> rusqlite::Result<i64> {
    db.query_row("SELECT count(*) FROM pragma_table_info('library_records') WHERE name IN ('confirmations','confirmed')", [], |r| r.get(0))
}
fn snippets_present(db: &Connection) -> rusqlite::Result<bool> {
    db.query_row(
        "SELECT EXISTS(SELECT 1 FROM sqlite_schema WHERE type='table' AND name='library_snippets')",
        [],
        |r| r.get(0),
    )
}

pub fn open_library(path: &Path, timeout: Duration) -> Result<Connection, crate::Error> {
    let mut db = Connection::open(path)?;
    db.busy_timeout(timeout)?;
    db.pragma_update(None, "secure_delete", true)?;
    if identity(&db)?.0 == 0 {
        let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
        if identity(&tx)?.0 == 0 {
            let objects: i64 =
                tx.query_row("SELECT count(*) FROM sqlite_schema", [], |r| r.get(0))?;
            if objects != 0 {
                return Err(crate::Error::Version);
            }
            tx.execute_batch(SCHEMA)?;
            tx.execute_batch(LEARNING_COLUMNS)?;
            tx.execute_batch(SNIPPETS)?;
            tx.pragma_update(None, "application_id", APPLICATION_ID)?;
            tx.pragma_update(None, "user_version", 1)?;
        }
        tx.commit()?;
    }
    if identity(&db)? != (APPLICATION_ID, 1) {
        return Err(crate::Error::Version);
    }
    if learning_columns(&db)? != 2 || !snippets_present(&db)? {
        let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
        match learning_columns(&tx)? {
            0 => tx.execute_batch(LEARNING_COLUMNS)?,
            2 => (),
            _ => return Err(crate::Error::Version),
        }
        if !snippets_present(&tx)? {
            tx.execute_batch(SNIPPETS)?;
        }
        tx.commit()?;
    }
    Ok(db)
}

pub fn next_revision(db: &Connection) -> Result<i64, crate::Error> {
    let version: i64 = db.query_row("SELECT version FROM library_state", [], |r| r.get(0))?;
    let revision = version.checked_add(1).ok_or(crate::Error::Invalid)?;
    db.execute("UPDATE library_state SET version=?1", [revision])?;
    Ok(revision)
}

pub fn shortcut_code(value: &str) -> Result<String, crate::Error> {
    if value.is_empty()
        || value.len() > 128
        || !value
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'\'')
    {
        return Err(crate::Error::Invalid);
    }
    Ok(value.to_ascii_lowercase())
}
