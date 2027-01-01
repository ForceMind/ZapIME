// SPDX-License-Identifier: GPL-3.0-only
//! 四端共享的本地个人数据。修订用于并发校验，时间不决定覆盖胜负。
#![forbid(unsafe_code)]
use rusqlite::{params, Connection, OptionalExtension, Transaction};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{collections::HashSet, path::Path};
use uuid::Uuid;

pub mod backup;
mod candidate_updates;
pub use candidate_updates::CandidateUpdates;
pub mod first_publish;
pub mod inventory;
pub mod panel;
pub mod pull;
pub mod quarantine;
pub mod schedule;
pub mod scoped_conflicts;
pub mod sync;
mod sync_origin;

const MAX_ARCHIVE_BYTES: usize = 32 * 1024 * 1024;
const MAX_RECORDS: usize = 100_000;

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("storage_error")]
    Storage(#[from] rusqlite::Error),
    #[error("invalid_archive")]
    Json(#[from] serde_json::Error),
    #[error("invalid_record")]
    Invalid,
    #[error("revision_conflict")]
    Conflict,
    #[error("operation_id_reused")]
    OperationReused,
    #[error("candidate_position_conflict")]
    PositionConflict,
    #[error("duplicate_dictionary_entry")]
    Duplicate,
    #[error("unsupported_schema_version")]
    Version,
    #[error("archive_integrity_failed")]
    Integrity,
    #[error("restore_requires_empty_profile")]
    NotEmpty,
    #[error("sync_profile_mismatch")]
    SyncProfile,
    #[error("sync_operation_out_of_order")]
    SyncOrder,
    #[error("invalid_sync_acknowledgement")]
    SyncAck,
    #[error("sync_cursor_mismatch")]
    SyncCursor,
    #[error("invalid_sync_history")]
    SyncHistory,
    #[error("sync_local_conflict")]
    SyncLocalConflict,
    #[error("sync_workspace_binding_mismatch")]
    SyncWorkspace,
    #[error("sync_operation_origin_unverified")]
    SyncOrigin,
    #[error("retained_pull_capacity_reached")]
    RetainedFull,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "type", rename_all = "snake_case", deny_unknown_fields)]
pub enum Content {
    Dictionary {
        scheme: String,
        code: String,
        text: String,
        weight: i64,
    },
    CandidateRule {
        scheme: String,
        code: String,
        text: String,
        position: u8,
    },
    Snippet {
        code: String,
        text: String,
        tags: Vec<String>,
    },
    Favorite {
        title: String,
        text: String,
    },
    Clipboard {
        text: String,
        expires_at_ms: u64,
        pinned: bool,
    },
}
impl Content {
    pub fn kind(&self) -> u8 {
        match self {
            Self::Dictionary { .. } => 1,
            Self::CandidateRule { .. } => 2,
            Self::Snippet { .. } => 3,
            Self::Favorite { .. } => 4,
            Self::Clipboard { .. } => 5,
        }
    }
    fn validate(&self) -> Result<(), Error> {
        let (text, code) = match self {
            Self::Dictionary {
                scheme, code, text, ..
            }
            | Self::CandidateRule {
                scheme, code, text, ..
            } => {
                if scheme != "pinyin" && scheme != "english" {
                    return Err(Error::Invalid);
                }
                (text, Some(code))
            }
            Self::Snippet { code, text, tags } => {
                if tags.len() > 32 || tags.iter().any(|t| t.len() > 128) {
                    return Err(Error::Invalid);
                }
                (text, Some(code))
            }
            Self::Favorite { title, text } => {
                if title.len() > 1024 {
                    return Err(Error::Invalid);
                }
                (text, None)
            }
            Self::Clipboard {
                text,
                expires_at_ms,
                ..
            } => {
                if *expires_at_ms == 0 {
                    return Err(Error::Invalid);
                }
                (text, None)
            }
        };
        if text.is_empty() || text.len() > 65536 || text.contains('\0') {
            return Err(Error::Invalid);
        }
        if let Some(code) = code {
            if code.is_empty()
                || code.len() > 128
                || !code
                    .bytes()
                    .all(|b| b.is_ascii_lowercase() || b == b'\'' || b.is_ascii_digit())
            {
                return Err(Error::Invalid);
            }
        }
        if let Self::CandidateRule { position, .. } = self {
            if !(1..=40).contains(position) {
                return Err(Error::Invalid);
            }
        }
        Ok(())
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Record {
    pub id: Uuid,
    pub revision: u64,
    pub device_id: Uuid,
    pub deleted: bool,
    pub content: Content,
}
#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct ArchiveBody {
    schema_version: u32,
    records: Vec<Record>,
}
#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Archive {
    body: ArchiveBody,
    sha256: String,
}

fn parse_archive(bytes: &[u8]) -> Result<Archive, Error> {
    if bytes.len() > MAX_ARCHIVE_BYTES {
        return Err(Error::Invalid);
    }
    let archive: Archive = serde_json::from_slice(bytes)?;
    if archive.body.schema_version != 1 {
        return Err(Error::Version);
    }
    if hex::encode(Sha256::digest(serde_json::to_vec(&archive.body)?)) != archive.sha256 {
        return Err(Error::Integrity);
    }
    if archive.body.records.len() > MAX_RECORDS {
        return Err(Error::Invalid);
    }
    let mut seen = HashSet::new();
    let mut dictionary_keys = HashSet::new();
    let mut candidate_slots = HashSet::new();
    let mut candidate_keys = HashSet::new();
    for record in &archive.body.records {
        if record.id.is_nil()
            || record.device_id.is_nil()
            || record.revision == 0
            || record.revision > i64::MAX as u64
            || !seen.insert(record.id)
        {
            return Err(Error::Invalid);
        }
        record.content.validate()?;
        if !record.deleted {
            match &record.content {
                Content::Dictionary {
                    scheme, code, text, ..
                } => {
                    if !dictionary_keys.insert((scheme, code, text)) {
                        return Err(Error::Duplicate);
                    }
                }
                Content::CandidateRule {
                    scheme,
                    code,
                    text,
                    position,
                } => {
                    let unique_slot = candidate_slots.insert((scheme, code, position));
                    let unique_text = candidate_keys.insert((scheme, code, text));
                    if !unique_slot || !unique_text {
                        return Err(Error::PositionConflict);
                    }
                }
                _ => {}
            }
        }
    }
    Ok(archive)
}

pub struct Store {
    db: Connection,
}
impl Store {
    pub fn open(path: &Path) -> Result<Self, Error> {
        let mut db = Connection::open(path)?;
        db.busy_timeout(std::time::Duration::from_secs(2))?;
        let version: u32 = db.query_row("PRAGMA user_version", [], |r| r.get(0))?;
        if version > 2 {
            return Err(Error::Version);
        }
        db.execute_batch("PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL;")?;
        let tx = db.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
        let version: u32 = tx.query_row("PRAGMA user_version", [], |r| r.get(0))?;
        if version > 2 {
            return Err(Error::Version);
        }
        tx.execute_batch("
            CREATE TABLE IF NOT EXISTS records(id TEXT PRIMARY KEY, revision INTEGER NOT NULL, body TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS operations(id TEXT PRIMARY KEY, request TEXT NOT NULL, result TEXT NOT NULL, pending INTEGER NOT NULL);
            CREATE TABLE IF NOT EXISTS sync_queue(sequence INTEGER PRIMARY KEY AUTOINCREMENT,operation_id TEXT UNIQUE NOT NULL REFERENCES operations(id));
            CREATE TRIGGER IF NOT EXISTS queue_new_operation AFTER INSERT ON operations BEGIN INSERT INTO sync_queue(operation_id) VALUES(NEW.id); END;
            CREATE TABLE IF NOT EXISTS sync_uploads(operation_id TEXT PRIMARY KEY REFERENCES operations(id),wire TEXT NOT NULL,ack_revision INTEGER);
            CREATE TABLE IF NOT EXISTS sync_versions(record_id TEXT PRIMARY KEY,server_revision INTEGER NOT NULL);
            CREATE TABLE IF NOT EXISTS sync_received(operation_id TEXT PRIMARY KEY,server_revision INTEGER UNIQUE NOT NULL,fingerprint TEXT NOT NULL);
            CREATE INDEX IF NOT EXISTS sync_pending_record ON operations(pending,json_extract(result,'$.id'));
            ")?;
        // 只在旧库升级时回填；每次输入框重开都遍历历史会放大 IO，并使自增序列产生空洞。
        if version < 2 {
            tx.execute_batch("INSERT OR IGNORE INTO sync_queue(operation_id) SELECT id FROM operations ORDER BY rowid;")?;
        }
        tx.execute_batch("PRAGMA user_version=2;")?;
        panel::prepare_index(&tx)?;
        quarantine::prepare(&tx)?;
        sync_origin::prepare(&tx)?;
        tx.commit()?;
        Ok(Self { db })
    }
    /// 本地来源标识不等于同步认证凭据；只用于追踪编辑来源。
    pub fn device_id(&self) -> Result<Uuid, Error> {
        self.db.execute(
            "INSERT OR IGNORE INTO metadata VALUES('device_id',?1)",
            [Uuid::new_v4().to_string()],
        )?;
        let text: String = self.db.query_row(
            "SELECT value FROM metadata WHERE key='device_id'",
            [],
            |r| r.get(0),
        )?;
        Uuid::parse_str(&text).map_err(|_| Error::Invalid)
    }
    pub fn get(&self, id: Uuid) -> Result<Option<Record>, Error> {
        let value: Option<String> = self
            .db
            .query_row(
                "SELECT body FROM records WHERE id=?1",
                [id.to_string()],
                |r| r.get(0),
            )
            .optional()?;
        value
            .map(|s| serde_json::from_str(&s).map_err(Error::from))
            .transpose()
    }
    /// 写记录和离线操作为同一事务；重复操作只在请求字节一致时幂等。
    pub fn edit(
        &mut self,
        operation_id: Uuid,
        id: Uuid,
        expected_revision: u64,
        device_id: Uuid,
        content: Content,
        deleted: bool,
    ) -> Result<Record, Error> {
        content.validate()?;
        if operation_id.is_nil() || id.is_nil() || device_id.is_nil() {
            return Err(Error::Invalid);
        }
        let request =
            serde_json::to_string(&(id, expected_revision, device_id, &content, deleted))?;
        let tx = self
            .db
            .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
        let previous: Option<(String, String)> = tx
            .query_row(
                "SELECT request,result FROM operations WHERE id=?1",
                [operation_id.to_string()],
                |r| Ok((r.get(0)?, r.get(1)?)),
            )
            .optional()?;
        if let Some((old, result)) = previous {
            if request != old {
                return Err(Error::OperationReused);
            }
            return Ok(serde_json::from_str(&result)?);
        }
        if !deleted {
            Self::validate_unique(&tx, id, &content)?;
        }
        let current: i64 = tx
            .query_row(
                "SELECT revision FROM records WHERE id=?1",
                [id.to_string()],
                |r| r.get(0),
            )
            .optional()?
            .unwrap_or(0);
        if current < 0 || current as u64 != expected_revision {
            return Err(Error::Conflict);
        }
        let revision = (current as u64)
            .checked_add(1)
            .filter(|v| *v <= i64::MAX as u64)
            .ok_or(Error::Invalid)?;
        let record = Record {
            id,
            revision,
            device_id,
            deleted,
            content,
        };
        let result = serde_json::to_string(&record)?;
        tx.execute("INSERT INTO records VALUES(?1,?2,?3) ON CONFLICT(id) DO UPDATE SET revision=excluded.revision,body=excluded.body",params![id.to_string(),revision as i64,result])?;
        tx.execute(
            "INSERT INTO operations VALUES(?1,?2,?3,1)",
            params![operation_id.to_string(), request, result],
        )?;
        sync_origin::mark_local_mutation(&tx, operation_id, &record)?;
        tx.commit()?;
        self.publish_candidates(std::slice::from_ref(&record));
        Ok(record)
    }
    fn validate_unique(tx: &Transaction<'_>, id: Uuid, content: &Content) -> Result<(), Error> {
        match content {
            Content::CandidateRule {
                scheme,
                code,
                text,
                position,
            } => {
                let collision: Option<i64> = tx.query_row("SELECT 1 FROM records WHERE id<>?1 AND json_extract(body,'$.deleted')=0 AND json_extract(body,'$.content.type')='candidate_rule' AND json_extract(body,'$.content.scheme')=?2 AND json_extract(body,'$.content.code')=?3 AND (json_extract(body,'$.content.position')=?4 OR json_extract(body,'$.content.text')=?5) LIMIT 1",params![id.to_string(),scheme,code,position,text],|row|row.get(0)).optional()?;
                if collision.is_some() {
                    return Err(Error::PositionConflict);
                }
            }
            Content::Dictionary {
                scheme, code, text, ..
            } => {
                let duplicate: Option<i64> = tx.query_row("SELECT 1 FROM records WHERE id<>?1 AND json_extract(body,'$.deleted')=0 AND json_extract(body,'$.content.type')='dictionary' AND json_extract(body,'$.content.scheme')=?2 AND json_extract(body,'$.content.code')=?3 AND json_extract(body,'$.content.text')=?4 LIMIT 1",params![id.to_string(),scheme,code,text],|row|row.get(0)).optional()?;
                if duplicate.is_some() {
                    return Err(Error::Duplicate);
                }
            }
            _ => {}
        }
        Ok(())
    }
    pub fn records(&self, include_deleted: bool) -> Result<Vec<Record>, Error> {
        let mut stmt = self.db.prepare("SELECT body FROM records ORDER BY id")?;
        let mut records = Vec::new();
        for value in stmt.query_map([], |r| r.get::<_, String>(0))? {
            let record: Record = serde_json::from_str(&value?)?;
            if include_deleted || !record.deleted {
                records.push(record);
            }
        }
        Ok(records)
    }
    /// Count affected records once, even when an edit is also in conflict.
    /// A disabled category must never prevent switching to another server.
    pub fn workspace_pending_count(&self, scopes: u32) -> Result<u64, Error> {
        if scopes == 1 {
            return self.pending_count();
        }
        if scopes & !0b111010 != 0 {
            return Err(Error::Invalid);
        }
        if scopes == 0 {
            return Ok(0);
        }
        let tx = self.db.unchecked_transaction()?;
        let conflict = if scoped_conflicts::has_scope_tables(&tx)? {
            "UNION SELECT record_id FROM sync_scoped_conflicts WHERE (?1 & (1 << kind)) != 0"
        } else {
            ""
        };
        let count: i64 = tx.query_row(
            &format!(
                "SELECT count(*) FROM (SELECT DISTINCT json_extract(result,'$.id') FROM operations
             WHERE pending=1 AND (?1 & CASE json_extract(result,'$.content.type')
             WHEN 'dictionary' THEN 2 WHEN 'snippet' THEN 8 WHEN 'favorite' THEN 16
             WHEN 'clipboard' THEN 32 ELSE 0 END) != 0 {conflict})"
            ),
            [scopes],
            |r| r.get(0),
        )?;
        u64::try_from(count).map_err(|_| Error::Invalid)
    }

    pub fn pending_count(&self) -> Result<u64, Error> {
        let count: i64 =
            self.db
                .query_row("SELECT count(*) FROM operations WHERE pending=1", [], |r| {
                    r.get(0)
                })?;
        u64::try_from(count).map_err(|_| Error::Invalid)
    }
    /// 明文开放格式，调用方必须取得用户显式选择；不包含账号令牌或密钥。
    pub fn export_plaintext(&self) -> Result<Vec<u8>, Error> {
        let body = ArchiveBody {
            schema_version: 1,
            records: self.records(true)?,
        };
        let bytes = serde_json::to_vec(&body)?;
        let sha256 = hex::encode(Sha256::digest(&bytes));
        let archive = serde_json::to_vec(&Archive { body, sha256 })?;
        if archive.len() > MAX_ARCHIVE_BYTES {
            return Err(Error::Invalid);
        }
        Ok(archive)
    }
    /// 首版只恢复到空资料库；校验全部完成后一次事务导入，失败不覆盖已有数据。
    pub fn restore_plaintext(&mut self, bytes: &[u8]) -> Result<(), Error> {
        self.restore_plaintext_checked(bytes, false).map(|_| ())
    }
    /// Encrypted local snapshots may only enter a completely fresh, unbound profile.
    pub fn restore_unbound_plaintext(&mut self, bytes: &[u8]) -> Result<usize, Error> {
        self.restore_plaintext_checked(bytes, true)
    }
    fn restore_plaintext_checked(&mut self, bytes: &[u8], fresh: bool) -> Result<usize, Error> {
        let archive = parse_archive(bytes)?;
        let tx = self
            .db
            .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
        let count: i64 = tx.query_row("SELECT count(*) FROM records", [], |r| r.get(0))?;
        if count != 0 {
            return Err(Error::NotEmpty);
        }
        if fresh {
            if tx.query_row::<u32, _, _>("PRAGMA user_version", [], |r| r.get(0))? != 2 {
                return Err(Error::Version);
            }
            let state: bool = tx.query_row(
                "SELECT EXISTS(SELECT 1 FROM metadata WHERE substr(key,1,5)='sync_')
                 OR EXISTS(SELECT 1 FROM operations) OR EXISTS(SELECT 1 FROM sync_queue)
                 OR EXISTS(SELECT 1 FROM sync_uploads) OR EXISTS(SELECT 1 FROM sync_versions)
                 OR EXISTS(SELECT 1 FROM sync_received) OR EXISTS(SELECT 1 FROM sync_retained_pulls)",
                [], |r| r.get(0),
            )?;
            if state {
                return Err(Error::NotEmpty);
            }
        }
        for record in &archive.body.records {
            tx.execute(
                "INSERT INTO records VALUES(?1,?2,?3)",
                params![
                    record.id.to_string(),
                    record.revision as i64,
                    serde_json::to_string(record)?
                ],
            )?;
        }
        tx.commit()?;
        Ok(archive.body.records.len())
    }
    /// 只清理临时剪贴板；永久收藏没有过期字段，不参与自动清理。
    pub fn expire_clipboard(&mut self, now_ms: u64, device_id: Uuid) -> Result<usize, Error> {
        let expired = self.records(false)?.into_iter().filter(|r|matches!(r.content,Content::Clipboard { expires_at_ms,.. } if expires_at_ms<=now_ms)).collect::<Vec<_>>();
        let mut count = 0;
        for record in expired {
            self.edit(
                Uuid::new_v4(),
                record.id,
                record.revision,
                device_id,
                record.content,
                true,
            )?;
            count += 1;
        }
        Ok(count)
    }
}
