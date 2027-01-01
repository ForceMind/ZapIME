// SPDX-License-Identifier: GPL-3.0-only
//! User choices for authenticated, scoped sync pages that conflicted with a
//! local record. A choice never advances a cursor or changes a frozen request.
use crate::{
    sync::{require_profile, workspace_binding, workspace_budget, WorkspaceBinding},
    Content, Error, Record, Store,
};
use rusqlite::{params, OptionalExtension, Transaction, TransactionBehavior};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use uuid::Uuid;

#[derive(Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct ScopedConflict {
    pub token: String,
    pub kind: u8,
    pub local: Record,
    pub remote: Record,
    pub remote_revision: u64,
}

impl ScopedConflict {
    pub(crate) fn new(
        local: Record,
        remote: Record,
        revision: u64,
        fingerprint: &str,
    ) -> Result<Self, Error> {
        let token = hex::encode(Sha256::digest(serde_json::to_vec(&(
            &local,
            &remote,
            revision,
            fingerprint,
        ))?));
        Ok(Self {
            token,
            kind: local.content.kind(),
            local,
            remote,
            remote_revision: revision,
        })
    }
}

pub(crate) fn prepare(tx: &Transaction<'_>) -> Result<(), Error> {
    // Upgrade both constrained tables together without losing any receipts.
    let old: i64 = tx.query_row(
        "SELECT count(*) FROM sqlite_schema WHERE type='table' AND name IN
        ('sync_scoped_progress','sync_scoped_receipts') AND sql LIKE '%IN(1,3,4)%'",
        [],
        |r| r.get(0),
    )?;
    if old == 2 {
        tx.execute_batch(
            "ALTER TABLE sync_scoped_progress RENAME TO s7_old_progress;
                          ALTER TABLE sync_scoped_receipts RENAME TO s7_old_receipts;",
        )?;
    } else if old != 0 {
        return Err(Error::SyncWorkspace);
    }
    tx.execute_batch(
        "CREATE TABLE IF NOT EXISTS sync_scoped_conflicts(
        record_id TEXT PRIMARY KEY,kind INTEGER NOT NULL,token TEXT UNIQUE NOT NULL,
        body TEXT NOT NULL,choice TEXT);
        CREATE TABLE IF NOT EXISTS sync_scoped_local_copies(
        id TEXT PRIMARY KEY,body TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS sync_scoped_progress(
        kind INTEGER PRIMARY KEY CHECK(kind IN(1,3,4,5)),ordinal INTEGER NOT NULL CHECK(ordinal>=0),
        last_revision INTEGER NOT NULL CHECK(last_revision>=0));
        CREATE TABLE IF NOT EXISTS sync_scoped_receipts(
        operation_id TEXT PRIMARY KEY REFERENCES sync_received(operation_id),kind INTEGER NOT NULL CHECK(kind IN(1,3,4,5)),
        ordinal INTEGER NOT NULL CHECK(ordinal>0),revision INTEGER NOT NULL CHECK(revision>0),UNIQUE(kind,ordinal));
        CREATE TABLE IF NOT EXISTS sync_superseded_uploads(
        operation_id TEXT PRIMARY KEY REFERENCES sync_uploads(operation_id),
        successor INTEGER NOT NULL CHECK(successor>0));",
    )?;
    if old == 2 {
        tx.execute_batch(
            "INSERT INTO sync_scoped_progress SELECT * FROM s7_old_progress;
                         INSERT INTO sync_scoped_receipts SELECT * FROM s7_old_receipts;
                         DROP TABLE s7_old_receipts; DROP TABLE s7_old_progress;",
        )?;
    }
    Ok(())
}

pub(crate) fn has_scope_tables(tx: &Transaction<'_>) -> Result<bool, Error> {
    let count:i64=tx.query_row("SELECT count(*) FROM sqlite_schema WHERE type='table' AND name IN
        ('sync_scoped_progress','sync_scoped_receipts','sync_superseded_uploads','sync_scoped_conflicts','sync_scoped_local_copies')",
        [],|row|row.get(0))?;
    match count {
        0 => Ok(false),
        5 => Ok(true),
        _ => Err(Error::SyncWorkspace),
    }
}

pub(crate) fn progress(tx: &Transaction<'_>, kind: u8) -> Result<(u64, u64), Error> {
    if !has_scope_tables(tx)? {
        return Ok((0, 0));
    }
    let (ordinal, last): (i64, i64) = tx
        .query_row(
            "SELECT ordinal,last_revision FROM sync_scoped_progress WHERE kind=?1",
            [kind],
            |r| Ok((r.get(0)?, r.get(1)?)),
        )
        .optional()?
        .unwrap_or((0, 0));
    Ok((
        u64::try_from(ordinal).map_err(|_| Error::SyncWorkspace)?,
        u64::try_from(last).map_err(|_| Error::SyncWorkspace)?,
    ))
}
fn require_binding(tx: &Transaction<'_>, binding: &WorkspaceBinding) -> Result<(), Error> {
    require_profile(tx, binding.profile_id)?;
    if workspace_binding(tx)?.as_ref() != Some(binding) {
        return Err(Error::SyncWorkspace);
    }
    Ok(())
}
pub(crate) fn remember(tx: &Transaction<'_>, conflict: &ScopedConflict) -> Result<(), Error> {
    prepare(tx)?;
    let count: i64 = tx.query_row("SELECT count(*) FROM sync_scoped_conflicts", [], |r| {
        r.get(0)
    })?;
    let exists: bool = tx.query_row(
        "SELECT EXISTS(SELECT 1 FROM sync_scoped_conflicts WHERE record_id=?1)",
        [conflict.local.id.to_string()],
        |r| r.get(0),
    )?;
    if count >= 100 && !exists {
        return Err(Error::RetainedFull);
    }
    tx.execute("INSERT INTO sync_scoped_conflicts(record_id,kind,token,body) VALUES(?1,?2,?3,?4)
        ON CONFLICT(record_id) DO UPDATE SET kind=excluded.kind,token=excluded.token,body=excluded.body,
        choice=CASE WHEN sync_scoped_conflicts.token=excluded.token THEN sync_scoped_conflicts.choice ELSE NULL END",
        params![conflict.local.id.to_string(),conflict.kind,conflict.token,serde_json::to_string(conflict)?])?;
    Ok(())
}
pub(crate) fn choice(
    tx: &Transaction<'_>,
    conflict: &ScopedConflict,
) -> Result<Option<String>, Error> {
    prepare(tx)?;
    Ok(tx
        .query_row(
            "SELECT choice FROM sync_scoped_conflicts WHERE record_id=?1 AND token=?2 AND body=?3",
            params![
                conflict.local.id.to_string(),
                conflict.token,
                serde_json::to_string(conflict)?
            ],
            |r| r.get::<_, Option<String>>(0),
        )
        .optional()?
        .flatten())
}
pub(crate) fn complete(tx: &Transaction<'_>, conflict: &ScopedConflict) -> Result<(), Error> {
    tx.execute(
        "DELETE FROM sync_scoped_conflicts WHERE record_id=?1 AND token=?2",
        params![conflict.local.id.to_string(), conflict.token],
    )?;
    Ok(())
}

pub(crate) fn copy_local(tx: &Transaction<'_>, record: &Record) -> Result<(), Error> {
    prepare(tx)?;
    let count: i64 = tx.query_row("SELECT count(*) FROM sync_scoped_local_copies", [], |r| {
        r.get(0)
    })?;
    if count >= 1000 {
        return Err(Error::RetainedFull);
    }
    let id = Uuid::new_v4();
    tx.execute(
        "INSERT INTO sync_scoped_local_copies VALUES(?1,?2)",
        params![id.to_string(), serde_json::to_string(record)?],
    )?;
    Ok(())
}

/// Write a newly chosen local revision. The original operations and encrypted
/// requests remain intact. Their pending flags are retired only once a
/// different authenticated successor proves they cannot have been accepted.
pub(crate) fn new_local_revision(
    tx: &Transaction<'_>,
    previous: Option<&Record>,
    id: Uuid,
    local: &Record,
    content: Content,
    deleted: bool,
) -> Result<Record, Error> {
    if !deleted {
        Store::validate_unique(tx, id, &content)?;
    }
    let expected = previous.map_or(0, |p| p.revision);
    let revision = expected
        .checked_add(1)
        .filter(|r| *r <= i64::MAX as u64)
        .ok_or(Error::Invalid)?;
    let result = Record {
        id,
        revision,
        device_id: local.device_id,
        deleted,
        content,
    };
    let request =
        serde_json::to_string(&(id, expected, result.device_id, &result.content, deleted))?;
    let body = serde_json::to_string(&result)?;
    let operation = Uuid::new_v4();
    tx.execute("INSERT INTO records VALUES(?1,?2,?3) ON CONFLICT(id) DO UPDATE SET revision=excluded.revision,body=excluded.body",
        params![id.to_string(),revision as i64,body])?;
    tx.execute(
        "INSERT INTO operations VALUES(?1,?2,?3,1)",
        params![operation.to_string(), request, body],
    )?;
    crate::sync_origin::mark_local_mutation(tx, operation, &result)?;
    Ok(result)
}

#[derive(Serialize)]
pub struct LocalCopy {
    pub id: Uuid,
    pub record: Record,
}

impl Store {
    pub fn scoped_conflicts(
        &mut self,
        binding: &WorkspaceBinding,
        kind: u8,
    ) -> Result<Vec<ScopedConflict>, Error> {
        crate::sync::scoped_content_type(kind)?;
        workspace_budget(&mut self.db, |db| {
            let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
            require_binding(&tx, binding)?;
            prepare(&tx)?;
            let mut stmt=tx.prepare("SELECT body FROM sync_scoped_conflicts WHERE kind=?1 AND choice IS NULL ORDER BY record_id LIMIT 1")?;
            let mut conflicts = Vec::new();
            for row in stmt.query_map([kind], |r| r.get::<_, String>(0))? {
                conflicts.push(serde_json::from_str(&row?)?);
            }
            Ok(conflicts)
        })
    }
    pub fn choose_scoped_conflict(
        &mut self,
        binding: &WorkspaceBinding,
        token: &str,
        choice: &str,
    ) -> Result<(), Error> {
        if token.len() != 64
            || !token.bytes().all(|b| b.is_ascii_hexdigit())
            || !["local", "remote", "both"].contains(&choice)
        {
            return Err(Error::Invalid);
        }
        workspace_budget(&mut self.db, |db| {
            let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
            require_binding(&tx, binding)?;
            prepare(&tx)?;
            let body: String = tx
                .query_row(
                    "SELECT body FROM sync_scoped_conflicts WHERE token=?1 AND choice IS NULL",
                    [token],
                    |r| r.get(0),
                )
                .optional()?
                .ok_or(Error::Conflict)?;
            let item: ScopedConflict = serde_json::from_str(&body)?;
            let current: String = tx
                .query_row(
                    "SELECT body FROM records WHERE id=?1",
                    [item.local.id.to_string()],
                    |r| r.get(0),
                )
                .optional()?
                .ok_or(Error::Conflict)?;
            if serde_json::from_str::<Record>(&current)? != item.local
                || (choice == "both" && (item.local.deleted || item.remote.deleted))
            {
                return Err(Error::Conflict);
            }
            tx.execute(
                "UPDATE sync_scoped_conflicts SET choice=?1 WHERE token=?2",
                params![choice, token],
            )?;
            tx.commit()?;
            Ok(())
        })
    }
    pub fn scoped_local_copies(
        &mut self,
        binding: &WorkspaceBinding,
    ) -> Result<Vec<LocalCopy>, Error> {
        workspace_budget(&mut self.db, |db| {
            let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
            require_binding(&tx, binding)?;
            prepare(&tx)?;
            let mut stmt =
                tx.prepare("SELECT id,body FROM sync_scoped_local_copies ORDER BY (json_extract(body,'$.content.type')='snippet') DESC,id LIMIT 1")?;
            let mut copies = Vec::new();
            for item in
                stmt.query_map([], |r| Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?)))?
            {
                let (id, body) = item?;
                copies.push(LocalCopy {
                    id: Uuid::parse_str(&id).map_err(|_| Error::Invalid)?,
                    record: serde_json::from_str(&body)?,
                });
            }
            Ok(copies)
        })
    }
    pub fn assign_scoped_snippet_copy(
        &mut self,
        binding: &WorkspaceBinding,
        id: Uuid,
        code: String,
    ) -> Result<(), Error> {
        let assigned = workspace_budget(&mut self.db, |db| {
            let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
            require_binding(&tx, binding)?;
            prepare(&tx)?;
            let body: String = tx.query_row(
                "SELECT body FROM sync_scoped_local_copies WHERE id=?1",
                [id.to_string()],
                |r| r.get(0),
            )?;
            let local: Record = serde_json::from_str(&body)?;
            let Content::Snippet { text, tags, .. } = &local.content else {
                return Err(Error::Invalid);
            };
            let content = Content::Snippet {
                code,
                text: text.clone(),
                tags: tags.clone(),
            };
            content.validate()?;
            let record = new_local_revision(&tx, None, id, &local, content, false)?;
            tx.execute(
                "DELETE FROM sync_scoped_local_copies WHERE id=?1",
                [id.to_string()],
            )?;
            tx.commit()?;
            Ok(record)
        })?;
        self.publish_candidates(std::slice::from_ref(&assigned));
        Ok(())
    }
}
