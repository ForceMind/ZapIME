// SPDX-License-Identifier: GPL-3.0-only
//! Transactional storage boundary for already authenticated pull records.
//! Hosts must use the crypto-verifying sync layer, never raw server JSON here.
use crate::{
    sync::{
        acknowledge_in_tx, require_profile, server_revision, workspace_binding, workspace_budget,
        UploadOperation, WorkspaceBinding,
    },
    Error, Record, Store,
};
use rusqlite::{params, OptionalExtension, TransactionBehavior};
use sha2::{Digest, Sha256};
use uuid::Uuid;

pub struct RemoteRecord {
    pub publisher_id: Uuid,
    pub revision: u64,
    pub operation: UploadOperation,
    pub record: Record,
}
#[derive(Debug, Default, PartialEq, Eq)]
pub struct ApplyReport {
    pub cursor: u64,
    pub applied: usize,
    pub echoed: usize,
    pub unchanged: usize,
    /// Highest server revision of an outstanding local write first confirmed by this committed page.
    pub acknowledged_revision: u64,
}
struct PullPosition {
    after: u64,
    next: u64,
    head: u64,
    kind: Option<u8>,
}

impl Store {
    /// All records MUST already have passed AEAD and outer/body binding checks.
    /// A conflict rejects the entire page and retains local edits and cursor.
    /// This initial boundary stops on conflicts; it does not resolve them.
    pub fn apply_verified_pull(
        &mut self,
        profile: Uuid,
        after: u64,
        next: u64,
        head: u64,
        changes: &[RemoteRecord],
    ) -> Result<ApplyReport, Error> {
        self.apply_pull(
            profile,
            PullPosition {
                after,
                next,
                head,
                kind: None,
            },
            changes,
            None,
        )
    }

    /// The crypto-verifying caller must additionally prove every operation uses
    /// the given current root. Only actual row writes acquire a source marker.
    pub fn apply_verified_workspace_pull(
        &mut self,
        binding: &WorkspaceBinding,
        after: u64,
        next: u64,
        head: u64,
        changes: &[RemoteRecord],
    ) -> Result<ApplyReport, Error> {
        self.apply_pull(
            binding.profile_id,
            PullPosition {
                after,
                next,
                head,
                kind: None,
            },
            changes,
            Some(binding),
        )
    }

    pub fn scoped_cursor(&mut self, binding: &WorkspaceBinding, kind: u8) -> Result<u64, Error> {
        crate::sync::scoped_content_type(kind)?;
        workspace_budget(&mut self.db, |db| {
            let tx = db.transaction()?;
            require_profile(&tx, binding.profile_id)?;
            if workspace_binding(&tx)?.as_ref() != Some(binding) {
                return Err(Error::SyncWorkspace);
            }
            Ok(crate::scoped_conflicts::progress(&tx, kind)?.0)
        })
    }

    /// Each selected category has its own ordinal and a monotone account
    /// revision. A previous full pull may be replayed only against an identical
    /// receipt. The legacy global cursor never advances on a scoped response.
    pub fn apply_verified_scoped_pull(
        &mut self,
        binding: &WorkspaceBinding,
        kind: u8,
        after: u64,
        next: u64,
        head: u64,
        changes: &[RemoteRecord],
    ) -> Result<ApplyReport, Error> {
        crate::sync::scoped_content_type(kind)?;
        self.apply_pull(
            binding.profile_id,
            PullPosition {
                after,
                next,
                head,
                kind: Some(kind),
            },
            changes,
            Some(binding),
        )
    }

    fn apply_pull(
        &mut self,
        profile: Uuid,
        position: PullPosition,
        changes: &[RemoteRecord],
        binding: Option<&WorkspaceBinding>,
    ) -> Result<ApplyReport, Error> {
        let PullPosition {
            after,
            next,
            head,
            kind,
        } = position;
        if after > i64::MAX as u64
            || head > i64::MAX as u64
            || changes.len() > 100
            || after.checked_add(changes.len() as u64) != Some(next)
            || next > head
            || (changes.is_empty() && head != after)
        {
            return Err(Error::SyncHistory);
        }
        let mut previous = 0;
        for (index, change) in changes.iter().enumerate() {
            change.operation.validate()?;
            let record = &change.record;
            if change.publisher_id.is_nil()
                || kind.map_or(change.revision != after + index as u64 + 1, |kind| {
                    change.revision <= previous || change.operation.kind != kind
                })
                || change.revision > i64::MAX as u64
                || change.operation.base_revision >= change.revision
                || record.id != change.operation.record_id
                || record.id.is_nil()
                || record.device_id.is_nil()
                || record.revision == 0
                || record.revision > i64::MAX as u64
                || record.content.kind() != change.operation.kind
                || record.deleted != change.operation.deleted
                || binding.is_some_and(|bound| change.operation.key_id != bound.key_id)
            {
                return Err(Error::SyncHistory);
            }
            record.content.validate()?;
            previous = change.revision;
        }
        let mut blocked = None;
        let mut candidates = Vec::new();
        let result = workspace_budget(&mut self.db, |db| {
            let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
            require_profile(&tx, profile)?;
            if let Some(binding) = binding {
                if workspace_binding(&tx)?.as_ref() != Some(binding) {
                    return Err(Error::SyncWorkspace);
                }
                if !changes.is_empty() {
                    crate::sync_origin::prepare(&tx)?;
                }
            }
            let (saved, mut last) = match kind {
                Some(kind) => {
                    crate::scoped_conflicts::prepare(&tx)?;
                    crate::scoped_conflicts::progress(&tx, kind)?
                }
                None => {
                    let value: String = tx.query_row(
                        "SELECT value FROM metadata WHERE key='sync_cursor'",
                        [],
                        |r| r.get(0),
                    )?;
                    (value.parse::<u64>().map_err(|_| Error::Invalid)?, after)
                }
            };
            if saved != after {
                return Err(Error::SyncCursor);
            }
            let mut report = ApplyReport {
                cursor: next,
                ..ApplyReport::default()
            };
            for (index, change) in changes.iter().enumerate() {
                let op = &change.operation;
                if change.revision <= last {
                    return Err(Error::SyncHistory);
                }
                last = change.revision;
                let fingerprint = hex::encode(Sha256::digest(serde_json::to_vec(&(
                    profile,
                    change.publisher_id,
                    change.revision,
                    op,
                    &change.record,
                ))?));
                let received: Option<(i64, String)> = tx
                    .query_row(
                        "SELECT server_revision,fingerprint FROM sync_received WHERE operation_id=?1",
                        [op.operation_id.to_string()],
                        |r| Ok((r.get(0)?, r.get(1)?)),
                    )
                    .optional()?;
                // Never let an old authenticated operation resurrect a record under
                // a newly assigned outer revision. Cursor alone is insufficient.
                if let Some((revision, prior_fingerprint)) = received {
                    if revision != change.revision as i64 || prior_fingerprint != fingerprint {
                        return Err(Error::SyncHistory);
                    }
                    let from_other_transport = if kind.is_some() {
                        let global: String = tx.query_row(
                            "SELECT value FROM metadata WHERE key='sync_cursor'",
                            [],
                            |r| r.get(0),
                        )?;
                        global.parse::<u64>().map_err(|_| Error::SyncHistory)? >= change.revision
                    } else {
                        crate::scoped_conflicts::has_scope_tables(&tx)? && tx.query_row::<bool,_,_>(
                            "SELECT EXISTS(SELECT 1 FROM sync_scoped_receipts WHERE operation_id=?1 AND revision=?2 AND kind=?3)",
                            params![op.operation_id.to_string(),revision,op.kind], |r|r.get(0))?
                    };
                    if !from_other_transport {
                        return Err(Error::SyncHistory);
                    }
                    // When switching between global and scoped transport, a
                    // receipt may precede this transport's separate cursor.
                    report.unchanged += 1;
                    if let Some(kind) = kind {
                        tx.execute(
                            "INSERT INTO sync_scoped_receipts VALUES(?1,?2,?3,?4)",
                            params![
                                op.operation_id.to_string(),
                                kind,
                                (after + index as u64 + 1) as i64,
                                change.revision as i64
                            ],
                        )?;
                    }
                    continue;
                }
                let canonical: Option<String> = tx
                    .query_row(
                        "SELECT body FROM records WHERE id=?1",
                        [op.record_id.to_string()],
                        |r| r.get(0),
                    )
                    .optional()?;
                let current: Option<Record> = canonical
                    .map(|body| serde_json::from_str(&body))
                    .transpose()?;
                let known = server_revision(&tx, op.record_id)?;
                let local_operation: Option<String> = tx
                    .query_row(
                        "SELECT result FROM operations WHERE id=?1",
                        [op.operation_id.to_string()],
                        |r| r.get(0),
                    )
                    .optional()?;
                if let Some(snapshot) = local_operation {
                    let original: Record = serde_json::from_str(&snapshot)?;
                    let staged: Option<(String, Option<i64>)> = tx
                        .query_row(
                            "SELECT wire,ack_revision FROM sync_uploads WHERE operation_id=?1",
                            [op.operation_id.to_string()],
                            |r| Ok((r.get(0)?, r.get(1)?)),
                        )
                        .optional()?;
                    let Some((wire, ack)) = staged else {
                        return Err(Error::SyncHistory);
                    };
                    let frozen: UploadOperation = serde_json::from_str(&wire)?;
                    if frozen != *op || original != change.record || current.is_none() {
                        return Err(Error::SyncHistory);
                    }
                    if ack.is_some_and(|revision| revision < 0 || known < revision as u64) {
                        return Err(Error::SyncHistory);
                    }
                    acknowledge_in_tx(&tx, op.operation_id, change.revision)?;
                    report.echoed += 1;
                    if ack.is_none() {
                        report.acknowledged_revision = change.revision;
                    }
                } else if change.revision <= known {
                    // A newer local upload may have been acknowledged before its
                    // preceding account history is pulled. Do not regress it.
                    if current.is_none() {
                        return Err(Error::SyncHistory);
                    }
                    report.unchanged += 1;
                } else {
                    if op.base_revision != known {
                        return Err(Error::SyncHistory);
                    }
                    let pending:Option<i64>=tx.query_row("SELECT 1 FROM operations WHERE pending=1 AND json_extract(result,'$.id')=?1 LIMIT 1",[op.record_id.to_string()],|r|r.get(0)).optional()?;
                    let adopt = current.as_ref().is_some_and(|local| {
                        known == 0
                            && local.content == change.record.content
                            && local.deleted == change.record.deleted
                    });
                    if current
                        .as_ref()
                        .is_some_and(|local| local.content.kind() != op.kind)
                    {
                        return Err(Error::SyncHistory);
                    }
                    let mut resolution = None;
                    if pending.is_some() || (current.is_some() && known == 0 && !adopt) {
                        let Some(local) = current.as_ref().filter(|_| kind.is_some()) else {
                            return Err(Error::SyncLocalConflict);
                        };
                        let candidate = crate::scoped_conflicts::ScopedConflict::new(
                            local.clone(),
                            change.record.clone(),
                            change.revision,
                            &fingerprint,
                        )?;
                        let Some(choice) = crate::scoped_conflicts::choice(&tx, &candidate)? else {
                            blocked = Some(candidate);
                            return Err(Error::SyncLocalConflict);
                        };
                        if !["local", "remote", "both"].contains(&choice.as_str())
                            || (choice == "both" && (local.deleted || change.record.deleted))
                        {
                            return Err(Error::SyncLocalConflict);
                        }
                        // This different remote successor of the known server
                        // revision excludes every competing local request at it.
                        // Leave their request, ciphertext and origin rows intact.
                        tx.execute("INSERT INTO sync_superseded_uploads(operation_id,successor)
                            SELECT s.operation_id,?2 FROM sync_uploads s JOIN operations o ON o.id=s.operation_id
                            WHERE s.ack_revision IS NULL AND o.pending=1 AND json_extract(o.result,'$.id')=?1",
                            params![op.record_id.to_string(),change.revision as i64])?;
                        tx.execute("UPDATE operations SET pending=0 WHERE pending=1 AND json_extract(result,'$.id')=?1",
                            [op.record_id.to_string()])?;
                        resolution = Some((candidate, choice));
                    }
                    if adopt && resolution.is_none() {
                        report.unchanged += 1;
                    } else {
                        if !change.record.deleted {
                            Self::validate_unique(&tx, op.record_id, &change.record.content)?;
                        }
                        let revision = current
                            .as_ref()
                            .map(|record| record.revision)
                            .unwrap_or(0)
                            .checked_add(1)
                            .filter(|r| *r <= i64::MAX as u64)
                            .ok_or(Error::Invalid)?;
                        let mut record = change.record.clone();
                        record.revision = revision;
                        tx.execute("INSERT INTO records VALUES(?1,?2,?3) ON CONFLICT(id) DO UPDATE SET revision=excluded.revision,body=excluded.body",params![record.id.to_string(),revision as i64,serde_json::to_string(&record)?])?;
                        if let Some(binding) = binding {
                            crate::sync_origin::mark_pulled_record(&tx, binding, &record)?;
                        }
                        if let Some((item, choice)) = resolution {
                            if choice == "local" {
                                record = crate::scoped_conflicts::new_local_revision(
                                    &tx,
                                    Some(&record),
                                    record.id,
                                    &item.local,
                                    item.local.content.clone(),
                                    item.local.deleted,
                                )?;
                            } else if choice == "both" {
                                match &item.local.content {
                                    crate::Content::Snippet { .. } => {
                                        crate::scoped_conflicts::copy_local(&tx, &item.local)?
                                    }
                                    _ => match Self::validate_unique(
                                        &tx,
                                        Uuid::nil(),
                                        &item.local.content,
                                    ) {
                                        Ok(()) => {
                                            let copy = crate::scoped_conflicts::new_local_revision(
                                                &tx,
                                                None,
                                                Uuid::new_v4(),
                                                &item.local,
                                                item.local.content.clone(),
                                                false,
                                            )?;
                                            if copy.content.kind() <= 3 {
                                                candidates.push(copy);
                                            }
                                        }
                                        Err(Error::Duplicate) => {
                                            crate::scoped_conflicts::copy_local(&tx, &item.local)?
                                        }
                                        Err(error) => return Err(error),
                                    },
                                }
                            }
                            crate::scoped_conflicts::complete(&tx, &item)?;
                        }
                        // Applying a download never enqueues a new upload.
                        if record.content.kind() <= 3 {
                            candidates.push(record);
                        }
                        report.applied += 1;
                    }
                    tx.execute("INSERT INTO sync_versions VALUES(?1,?2) ON CONFLICT(record_id) DO UPDATE SET server_revision=excluded.server_revision",params![op.record_id.to_string(),change.revision as i64])?;
                }
                tx.execute(
                    "INSERT INTO sync_received VALUES(?1,?2,?3)",
                    params![
                        op.operation_id.to_string(),
                        change.revision as i64,
                        fingerprint
                    ],
                )?;
                if let Some(kind) = kind {
                    tx.execute(
                        "INSERT INTO sync_scoped_receipts VALUES(?1,?2,?3,?4)",
                        params![
                            op.operation_id.to_string(),
                            kind,
                            (after + index as u64 + 1) as i64,
                            change.revision as i64
                        ],
                    )?;
                }
            }
            if let Some(kind) = kind {
                tx.execute("INSERT INTO sync_scoped_progress VALUES(?1,?2,?3)
                    ON CONFLICT(kind) DO UPDATE SET ordinal=excluded.ordinal,last_revision=excluded.last_revision",
                    params![kind,next as i64,last as i64])?;
            } else {
                tx.execute(
                    "UPDATE metadata SET value=?1 WHERE key='sync_cursor'",
                    [next.to_string()],
                )?;
            }
            tx.commit()?;
            Ok(report)
        });
        if result.is_ok() {
            self.publish_candidates(&candidates);
        }
        if let (Err(Error::SyncLocalConflict), Some(conflict), Some(binding)) =
            (&result, blocked, binding)
        {
            workspace_budget(&mut self.db, |db| {
                let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
                require_profile(&tx, profile)?;
                if workspace_binding(&tx)?.as_ref() != Some(binding) {
                    return Err(Error::SyncWorkspace);
                }
                let current: Option<String> = tx
                    .query_row(
                        "SELECT body FROM records WHERE id=?1",
                        [conflict.local.id.to_string()],
                        |r| r.get(0),
                    )
                    .optional()?;
                if current
                    .as_deref()
                    .map(serde_json::from_str::<Record>)
                    .transpose()?
                    .as_ref()
                    != Some(&conflict.local)
                {
                    return Err(Error::SyncLocalConflict);
                }
                crate::scoped_conflicts::remember(&tx, &conflict)?;
                tx.commit()?;
                Ok(())
            })?;
        }
        result
    }
}
