// SPDX-License-Identifier: GPL-3.0-only
//! Windows W8: class-scoped, explicit transport-independent synchronization of
//! the existing W4 database. All state changes share its SQLite transactions.
use crate::{authenticate_changes, workspace::Material, Change};
use rusqlite::{params, Connection, OpenFlags, OptionalExtension, TransactionBehavior};
use serde::Deserialize;
use serde_json::{json, Value};
use std::{
    fs,
    path::Path,
    time::{Duration, SystemTime, UNIX_EPOCH},
};
use uuid::Uuid;
use zapime_crypto::Binding;
use zapime_data::{pull::RemoteRecord, sync::UploadOperation, Content, Record};
use zeroize::Zeroizing;

type Result<T> = std::result::Result<T, Error>;
const KINDS: [u8; 4] = [1, 3, 4, 5];

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("invalid")]
    Invalid,
    #[error("storage")]
    Storage,
    #[error("sync_workspace_binding_mismatch")]
    Binding,
    #[error("sync_history")]
    History,
    #[error("sync_cursor_mismatch")]
    Cursor,
    #[error("sync_ack_invalid")]
    Ack,
    #[error("sync_pull_required")]
    PullRequired,
    #[error("sync_frozen_device_mismatch")]
    FrozenDevice,
    #[error("sync_conflict_stale")]
    Stale,
    #[error("sync_conflict_choice")]
    Choice,
    #[error("duplicate")]
    Duplicate,
    #[error(transparent)]
    Page(#[from] crate::Error),
}
impl From<rusqlite::Error> for Error {
    fn from(_: rusqlite::Error) -> Self {
        Self::Storage
    }
}
impl From<serde_json::Error> for Error {
    fn from(_: serde_json::Error) -> Self {
        Self::Invalid
    }
}
impl From<zapime_data::Error> for Error {
    fn from(_: zapime_data::Error) -> Self {
        Self::Storage
    }
}

fn sql_u64(row: &rusqlite::Row<'_>, index: usize) -> rusqlite::Result<u64> {
    let value: i64 = row.get(index)?;
    u64::try_from(value).map_err(|_| rusqlite::Error::IntegralValueOutOfRange(index, value))
}
fn sql_optional_u64(row: &rusqlite::Row<'_>, index: usize) -> rusqlite::Result<Option<u64>> {
    row.get::<_, Option<i64>>(index)?
        .map(|value| {
            u64::try_from(value).map_err(|_| rusqlite::Error::IntegralValueOutOfRange(index, value))
        })
        .transpose()
}
fn uuid_value(request: &Value, name: &str) -> Result<Uuid> {
    let id = Uuid::parse_str(request[name].as_str().ok_or(Error::Invalid)?)
        .map_err(|_| Error::Invalid)?;
    if id.is_nil() {
        return Err(Error::Invalid);
    }
    Ok(id)
}
fn kind_value(request: &Value) -> Result<u8> {
    request["kind"]
        .as_u64()
        .and_then(|n| u8::try_from(n).ok())
        .filter(|n| KINDS.contains(n))
        .ok_or(Error::Invalid)
}
fn integer(request: &Value, name: &str) -> Result<u64> {
    request[name]
        .as_u64()
        .filter(|v| *v <= i64::MAX as u64)
        .ok_or(Error::Invalid)
}
fn now_ms() -> Result<i64> {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .ok()
        .and_then(|v| i64::try_from(v.as_millis()).ok())
        .ok_or(Error::Storage)
}
fn id_string(id: Uuid) -> String {
    id.to_string()
}

fn has_binding(db: &Connection) -> Result<bool> {
    Ok(db.query_row(
        "SELECT EXISTS(SELECT 1 FROM sqlite_schema WHERE type='table' AND name='w8_binding')",
        [],
        |r| r.get(0),
    )?)
}
fn prior_binding(db: &Connection) -> Result<Option<(String, String, String)>> {
    if !has_binding(db)? {
        return Ok(None);
    }
    let rows = db
        .prepare("SELECT account,key_id,fingerprint FROM w8_binding LIMIT 2")?
        .query_map([], |r| {
            Ok((
                r.get::<_, String>(0)?,
                r.get::<_, String>(1)?,
                r.get::<_, String>(2)?,
            ))
        })?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    if rows.len() != 1 {
        return Err(Error::Binding);
    }
    Ok(rows.into_iter().next())
}
fn expected_binding(account: Uuid, material: &Material) -> (String, String, String) {
    let descriptor = material.descriptor();
    (
        account.to_string(),
        descriptor.key_id.to_string(),
        descriptor.material_sha256,
    )
}
fn require_binding(db: &Connection, account: Uuid, material: &Material) -> Result<()> {
    if prior_binding(db)? != Some(expected_binding(account, material)) {
        return Err(Error::Binding);
    }
    Ok(())
}

/// Before login: no migration, creation, account adoption or data reads.
pub fn check_account(root: &Path, account: Uuid) -> Result<()> {
    inspected_db(root, account).map(|_| ())
}

fn inspected_db(root: &Path, account: Uuid) -> Result<Option<Connection>> {
    if account.is_nil() || !root.is_absolute() {
        return Err(Error::Invalid);
    }
    let path = root.join("library.sqlite3");
    match fs::symlink_metadata(&path) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Ok(metadata) if metadata.file_type().is_file() => (),
        _ => return Err(Error::Storage),
    }
    let db = Connection::open_with_flags(
        path,
        OpenFlags::SQLITE_OPEN_READ_ONLY | OpenFlags::SQLITE_OPEN_NOFOLLOW,
    )?;
    db.busy_timeout(Duration::from_millis(200))?;
    let app: i64 = db.pragma_query_value(None, "application_id", |r| r.get(0))?;
    let version: i64 = db.pragma_query_value(None, "user_version", |r| r.get(0))?;
    if (app, version) != (0x5a_41_50_57, 1) {
        return Err(Error::Storage);
    }
    if let Some((bound, _, _)) = prior_binding(&db)? {
        if bound != account.to_string() {
            return Err(Error::Binding);
        }
        return Ok(Some(db));
    }
    Ok(None)
}

pub fn preflight(root: &Path, account: Uuid, request: &Value) -> Result<Value> {
    let db = inspected_db(root, account)?;
    if request["op"] == "preflight" {
        return Ok(json!({"allowed":true,"bound":db.is_some()}));
    }
    if request["op"] != "pending_count" {
        return Err(Error::Invalid);
    }
    let mut count = 0u64;
    if let Some(mut conn) = db {
        let tx = conn.transaction()?;
        let kinds = match request.get("kinds") {
            Some(v) => serde_json::from_value::<Vec<u8>>(v.clone()).map_err(|_| Error::Invalid)?,
            None => KINDS.to_vec(),
        };
        for (i, k) in kinds.iter().enumerate() {
            if !KINDS.contains(k) || kinds[..i].contains(k) {
                return Err(Error::Invalid);
            }
            count+=tx.query_row("SELECT count(*) FROM (SELECT id FROM w8_pending WHERE kind=?1 UNION SELECT local_id FROM w8_conflicts WHERE kind=?1 UNION SELECT record_id FROM w8_staged WHERE kind=?1 AND ack_revision IS NULL AND superseded_revision IS NULL)",[k],|r|sql_u64(r,0))?;
        }
    }
    Ok(json!({"pending":count}))
}

fn content_sql(alias: &str, kind: u8) -> String {
    match kind {
        1 => format!("json_object('type','dictionary','scheme','pinyin','code',{alias}.code,'text',{alias}.text,'weight',100)"),
        3 => format!("json_object('type','snippet','code',{alias}.code,'text',{alias}.text,'tags',json('[]'))"),
        4 => format!("json_object('type','favorite','title','','text',{alias}.text)"),
        5 => format!("json_object('type','clipboard','text',{alias}.text,'expires_at_ms',{alias}.expires,'pinned',json(CASE WHEN {alias}.pinned THEN 'true' ELSE 'false' END))"),
        _ => unreachable!("fixed schema kind"),
    }
}
fn record_table(kind: u8) -> &'static str {
    if kind == 3 {
        "library_snippets"
    } else {
        "library_records"
    }
}
fn kind_name(kind: u8) -> &'static str {
    match kind {
        1 => "word",
        3 => "snippet",
        4 => "favorite",
        5 => "clip",
        _ => unreachable!("validated kind"),
    }
}
fn capture_predicate(kind: u8, alias: &str) -> String {
    let extra = match kind {
        1 => format!(" AND {alias}.learned=0"),
        3 => format!(" AND {alias}.code<>''"),
        5 => format!(" AND {alias}.expires>0"),
        _ => String::new(),
    };
    format!("{alias}.kind='{}'{extra}", kind_name(kind))
}
fn journal_sql(kind: u8, alias: &str, deleted: bool, revision: &str) -> String {
    let content = content_sql(alias, kind);
    let deleted = u8::from(deleted);
    format!("INSERT INTO w8_pending(id,kind,local_revision,deleted,content)
        VALUES ({alias}.id,{kind},{revision},{deleted},{content})
        ON CONFLICT(id) DO UPDATE SET local_revision=excluded.local_revision,deleted=excluded.deleted,content=excluded.content;
        UPDATE w8_conflicts SET version=version+1 WHERE local_id={alias}.id;")
}
fn init(db: &Connection, account: Uuid, material: &Material) -> Result<()> {
    if let Some(existing) = prior_binding(db)? {
        if existing != expected_binding(account, material) {
            return Err(Error::Binding);
        }
        enable_clipboard(db)?;
        return prepare_replacement_publishers(db);
    }
    db.execute_batch(include_str!("windows_schema.sql"))?;
    let (account, key, fingerprint) = expected_binding(account, material);
    db.execute(
        "INSERT INTO w8_binding VALUES (?1,?2,?3)",
        params![account, key, fingerprint],
    )?;
    for kind in KINDS {
        install_capture(db, kind, true)?;
    }
    prepare_replacement_publishers(db)
}

fn install_capture(db: &Connection, kind: u8, seed_existing: bool) -> Result<()> {
    let seed = if seed_existing { "" } else { " AND 0" };
    let extra = if kind == 5 {
        " OR OLD.pinned IS NOT NEW.pinned OR OLD.expires IS NOT NEW.expires"
    } else {
        ""
    };
    let table = record_table(kind);
    let new = capture_predicate(kind, "NEW");
    let old = capture_predicate(kind, "OLD");
    let insert = journal_sql(kind, "NEW", false, "max(1,NEW.rev)");
    let delete = journal_sql(
        kind,
        "OLD",
        true,
        "max(1,OLD.rev+1,(SELECT version+1 FROM library_state))",
    );
    let content = content_sql("r", kind);
    let predicate = capture_predicate(kind, "r");
    db.execute_batch(&format!(
        "
            CREATE TRIGGER w8_insert_{kind} AFTER INSERT ON {table}
            WHEN (SELECT suppress FROM w8_control)=0 AND {new}
            BEGIN {insert} END;
            CREATE TRIGGER w8_update_{kind} AFTER UPDATE ON {table}
            WHEN (SELECT suppress FROM w8_control)=0 AND {new}
            AND (NOT ({old}) OR OLD.code IS NOT NEW.code OR OLD.text IS NOT NEW.text{extra})
            BEGIN {insert} END;
            CREATE TRIGGER w8_remove_{kind} AFTER UPDATE ON {table}
            WHEN (SELECT suppress FROM w8_control)=0 AND {old} AND NOT ({new})
            BEGIN {delete} END;
            CREATE TRIGGER w8_delete_{kind} AFTER DELETE ON {table}
            WHEN (SELECT suppress FROM w8_control)=0 AND {old}
            BEGIN {delete} END;
            INSERT INTO w8_pending(id,kind,local_revision,deleted,content)
            SELECT r.id,{kind},max(1,r.rev),0,{content} FROM {table} r WHERE {predicate}{seed};"
    ))?;
    Ok(())
}

// Preserve frozen requests and their foreign keys while expanding the three-class schema.
// All table names and DDL come from the bundled schema, never from SQLite metadata.
fn enable_clipboard(db: &Connection) -> Result<()> {
    if db.query_row(
        "SELECT EXISTS(SELECT 1 FROM w8_cursors WHERE kind=5)",
        [],
        |r| r.get::<_, bool>(0),
    )? {
        return Ok(());
    }
    let schema = include_str!("windows_schema.sql");
    prepare_replacement_publishers(db)?;
    db.execute_batch("CREATE TEMP TABLE s7_publishers AS SELECT * FROM w8_replacement_publishers; DROP TABLE w8_replacement_publishers;")?;
    for k in [1, 3, 4] {
        for op in ["insert", "update", "remove", "delete"] {
            db.execute_batch(&format!("DROP TRIGGER w8_{op}_{k};"))?;
        }
    }
    for stmt in schema.split(';').map(str::trim) {
        if let Some(t) = stmt
            .strip_prefix("CREATE TABLE ")
            .filter(|_| stmt.contains("CHECK(kind IN (1,3,4,5))"))
        {
            let name = t.split_once('(').ok_or(Error::Storage)?.0;
            db.execute_batch(&format!("ALTER TABLE {name} RENAME TO s7_previous; {stmt}; INSERT INTO {name} SELECT * FROM s7_previous; DROP TABLE s7_previous;"))?;
        } else if stmt.starts_with("CREATE INDEX ") || stmt.starts_with("CREATE UNIQUE INDEX ") {
            db.execute_batch(stmt)?;
        }
    }
    db.execute_batch("INSERT INTO w8_cursors VALUES(5,0,0,0);")?;
    prepare_replacement_publishers(db)?;
    db.execute_batch("INSERT INTO w8_replacement_publishers SELECT * FROM s7_publishers; ")?;
    for k in KINDS {
        install_capture(db, k, k == 5)?;
    }
    db.execute_batch("DROP TABLE temp.s7_publishers;")?;
    Ok(())
}

fn prepare_replacement_publishers(db: &Connection) -> Result<()> {
    db.execute_batch(
        "CREATE TABLE IF NOT EXISTS w8_replacement_publishers(
        operation_id TEXT NOT NULL REFERENCES w8_staged(operation_id),
        device_id TEXT NOT NULL, PRIMARY KEY(operation_id,device_id))",
    )?;
    Ok(())
}

#[derive(Clone)]
struct Pending {
    id: Uuid,
    kind: u8,
    revision: u64,
    deleted: bool,
    content: Content,
}
fn pending_row(db: &Connection, id: Uuid) -> Result<Option<Pending>> {
    let row: Option<(u8, u64, bool, String)> = db
        .query_row(
            "SELECT kind,local_revision,deleted,content FROM w8_pending WHERE id=?1",
            [id_string(id)],
            |r| Ok((r.get(0)?, sql_u64(r, 1)?, r.get(2)?, r.get(3)?)),
        )
        .optional()?;
    row.map(|(kind, revision, deleted, content)| {
        let content: Content = serde_json::from_str(&content)?;
        if !KINDS.contains(&kind) || content.kind() != kind || revision == 0 {
            return Err(Error::History);
        }
        content.validate().map_err(|_| Error::Invalid)?;
        Ok(Pending {
            id,
            kind,
            revision,
            deleted,
            content,
        })
    })
    .transpose()
}
fn local_row(db: &Connection, kind: u8, id: Uuid) -> Result<Option<Pending>> {
    let table = record_table(kind);
    let name = kind_name(kind);
    let content = content_sql("r", kind);
    let eligibility = if kind == 1 { " AND learned=0" } else { "" };
    let row: Option<(u64, String)> = db
        .query_row(
            &format!(
                "SELECT max(1,rev),{content} FROM {table} r WHERE id=?1 AND kind=?2{eligibility}"
            ),
            params![id_string(id), name],
            |r| Ok((sql_u64(r, 0)?, r.get(1)?)),
        )
        .optional()?;
    row.map(|(revision, content)| {
        Ok(Pending {
            id,
            kind,
            revision,
            deleted: false,
            content: serde_json::from_str(&content)?,
        })
    })
    .transpose()
}
fn known(db: &Connection, id: Uuid) -> Result<Option<(u64, Record)>> {
    let row: Option<(u64, String)> = db
        .query_row(
            "SELECT revision,body FROM w8_known WHERE id=?1",
            [id_string(id)],
            |r| Ok((sql_u64(r, 0)?, r.get(1)?)),
        )
        .optional()?;
    row.map(|(revision, body)| Ok((revision, serde_json::from_str(&body)?)))
        .transpose()
}
fn put_known(db: &Connection, revision: u64, record: &Record) -> Result<()> {
    db.execute(
        "INSERT INTO w8_known(id,kind,revision,body) VALUES (?1,?2,?3,?4)
        ON CONFLICT(id) DO UPDATE SET revision=excluded.revision,body=excluded.body",
        params![
            id_string(record.id),
            record.content.kind(),
            revision as i64,
            serde_json::to_string(record)?
        ],
    )?;
    Ok(())
}
fn stash_pending(db: &Connection, pending: &Pending) -> Result<()> {
    db.execute("INSERT INTO w8_pending(id,kind,local_revision,deleted,content) VALUES (?1,?2,?3,?4,?5)
        ON CONFLICT(id) DO UPDATE SET local_revision=excluded.local_revision,deleted=excluded.deleted,content=excluded.content",
        params![id_string(pending.id),pending.kind,pending.revision as i64,pending.deleted,serde_json::to_string(&pending.content)?])?;
    Ok(())
}
fn clear_pending(db: &Connection, id: Uuid) -> Result<()> {
    db.execute("DELETE FROM w8_pending WHERE id=?1", [id_string(id)])?;
    Ok(())
}
impl Pending {
    fn record(&self, device_id: Uuid, prior: Option<&Record>) -> Record {
        let mut content = self.content.clone();
        // Preserve remote fields that the W4 editor does not expose.
        if let Some(prior) = prior {
            match (&mut content, &prior.content) {
                (
                    Content::Dictionary { scheme, weight, .. },
                    Content::Dictionary {
                        scheme: old_scheme,
                        weight: old_weight,
                        ..
                    },
                ) => {
                    *scheme = old_scheme.clone();
                    *weight = *old_weight;
                }
                (Content::Snippet { tags, .. }, Content::Snippet { tags: old, .. }) => {
                    *tags = old.clone()
                }
                (Content::Favorite { title, .. }, Content::Favorite { title: old, .. }) => {
                    *title = old.clone()
                }
                _ => (),
            }
        }
        Record {
            id: self.id,
            revision: self.revision,
            device_id,
            deleted: self.deleted,
            content,
        }
    }
}

struct Frozen {
    operation: UploadOperation,
    snapshot: Record,
    wire: Vec<u8>,
    device: Uuid,
    ack: Option<u64>,
    superseded: Option<u64>,
}
fn frozen_by(db: &Connection, operation_id: Uuid) -> Result<Option<Frozen>> {
    type StagedRow = (
        Vec<u8>,
        String,
        String,
        Option<u64>,
        Option<u64>,
        String,
        u8,
        u64,
    );
    let row: Option<StagedRow> = db.query_row(
        "SELECT wire,snapshot,device_id,ack_revision,superseded_revision,record_id,kind,local_revision
         FROM w8_staged WHERE operation_id=?1", [id_string(operation_id)],
        |r|Ok((r.get(0)?,r.get(1)?,r.get(2)?,sql_optional_u64(r,3)?,sql_optional_u64(r,4)?,
            r.get(5)?,r.get(6)?,sql_u64(r,7)?))).optional()?;
    row.map(
        |(wire, body, device, ack, superseded, id, kind, revision)| {
            let operation: UploadOperation = serde_json::from_slice(&wire)?;
            let snapshot: Record = serde_json::from_str(&body)?;
            let device = Uuid::parse_str(&device).map_err(|_| Error::History)?;
            if device.is_nil()
                || !KINDS.contains(&kind)
                || operation.operation_id != operation_id
                || operation.record_id.to_string() != id
                || operation.kind != kind
                || operation.to_wire()? != wire
                || snapshot.id != operation.record_id
                || snapshot.content.kind() != kind
                || snapshot.deleted != operation.deleted
                || snapshot.device_id != device
                || snapshot.revision != revision
                || revision == 0
            {
                return Err(Error::History);
            }
            snapshot.content.validate().map_err(|_| Error::History)?;
            Ok(Frozen {
                operation,
                snapshot,
                wire,
                device,
                ack,
                superseded,
            })
        },
    )
    .transpose()
}
fn active(db: &Connection, kind: u8) -> Result<Option<Frozen>> {
    let id:Option<String>=db.query_row("SELECT operation_id FROM w8_staged WHERE kind=?1 AND ack_revision IS NULL AND superseded_revision IS NULL",
        [kind],|r|r.get(0)).optional()?;
    id.map(|id| {
        frozen_by(db, Uuid::parse_str(&id).map_err(|_| Error::History)?)
            .and_then(|f| f.ok_or(Error::History))
    })
    .transpose()
}
fn verify_frozen(account: Uuid, material: &Material, frozen: &Frozen) -> Result<()> {
    let op = &frozen.operation;
    if op.key_id != material.key_id {
        return Err(Error::Binding);
    }
    let rev = op.base_revision.checked_add(1).ok_or(Error::History)?;
    let mut rows = authenticate_changes(
        account,
        vec![Change {
            account_id: account,
            device_id: frozen.device,
            revision: rev,
            operation: op.clone(),
        }],
        |key| (key == material.key_id).then_some(&material.key),
    )?;
    if rows.pop().ok_or(Error::History)?.record != frozen.snapshot {
        return Err(Error::History);
    }
    Ok(())
}
fn is_publisher(db: &Connection, frozen: &Frozen, device: Uuid) -> Result<bool> {
    if frozen.device == device {
        return Ok(true);
    }
    Ok(db.query_row(
        "SELECT EXISTS(SELECT 1 FROM w8_replacement_publishers
        WHERE operation_id=?1 AND device_id=?2)",
        params![id_string(frozen.operation.operation_id), id_string(device)],
        |r| r.get(0),
    )?)
}
fn stage(
    db: &Connection,
    account: Uuid,
    material: &Material,
    kind: u8,
    device: Uuid,
    replaces: Option<&Value>,
) -> Result<Value> {
    if let Some(frozen) = active(db, kind)? {
        verify_frozen(account, material, &frozen)?;
        if !is_publisher(db, &frozen, device)? {
            let prior = replaces
                .and_then(Value::as_array)
                .ok_or(Error::FrozenDevice)?;
            // The desktop worker supplies these IDs only after a fresh login
            // for the same account and rejection of the previous credential.
            if !prior
                .iter()
                .any(|id| id.as_str() == Some(frozen.device.to_string().as_str()))
            {
                return Err(Error::FrozenDevice);
            }
            // Preserve the original ciphertext, record author and operation ID.
            // Record the additional publisher durably before a network attempt.
            db.execute(
                "INSERT INTO w8_replacement_publishers(operation_id,device_id) VALUES (?1,?2)",
                params![id_string(frozen.operation.operation_id), id_string(device)],
            )?;
        }
        return Ok(
            json!({"operation_id":frozen.operation.operation_id,"wire":std::str::from_utf8(&frozen.wire).map_err(|_|Error::History)?}),
        );
    }
    let ready: bool = db.query_row("SELECT ready FROM w8_cursors WHERE kind=?1", [kind], |r| {
        r.get(0)
    })?;
    if !ready {
        return Err(Error::PullRequired);
    }
    // A never-published deletion needs no upload. A frozen or acknowledged
    // record remains tracked; we never coalesce an immutable request.
    db.execute("DELETE FROM w8_pending WHERE kind=?1 AND deleted=1
        AND NOT EXISTS(SELECT 1 FROM w8_known k WHERE k.id=w8_pending.id)
        AND NOT EXISTS(SELECT 1 FROM w8_staged s WHERE s.record_id=w8_pending.id)
        AND NOT EXISTS(SELECT 1 FROM w8_conflicts c WHERE c.id=w8_pending.id OR c.local_id=w8_pending.id)",[kind])?;
    let id: Option<String> = db
        .query_row(
            "SELECT id FROM w8_pending p WHERE kind=?1
        AND NOT EXISTS(SELECT 1 FROM w8_conflicts c WHERE c.id=p.id OR c.local_id=p.id)
        ORDER BY local_revision,id LIMIT 1",
            [kind],
            |r| r.get(0),
        )
        .optional()?;
    let Some(id) = id else {
        return Ok(json!({"operation_id":null,"wire":null}));
    };
    let id = Uuid::parse_str(&id).map_err(|_| Error::History)?;
    let pending = pending_row(db, id)?.ok_or(Error::History)?;
    let prior = known(db, id)?;
    let snapshot = pending.record(device, prior.as_ref().map(|(_, r)| r));
    snapshot.content.validate().map_err(|_| Error::Invalid)?;
    let operation_id = Uuid::new_v4();
    let plaintext = Zeroizing::new(serde_json::to_vec(&snapshot)?);
    if plaintext.len() > crate::client::MAX_RECORD_BYTES {
        return Err(Error::Invalid);
    }
    let envelope = zapime_crypto::seal(
        &material.key,
        &Binding {
            profile_id: account,
            record_id: id,
            operation_id,
            key_id: material.key_id,
            kind,
        },
        &plaintext,
    )
    .map_err(|_| Error::Storage)?;
    let operation = UploadOperation {
        operation_id,
        record_id: id,
        key_id: material.key_id,
        kind,
        base_revision: prior.map_or(0, |(r, _)| r),
        deleted: snapshot.deleted,
        envelope: serde_json::from_slice(&envelope)?,
    };
    let wire = operation.to_wire()?;
    db.execute(
        "INSERT INTO w8_staged(operation_id,record_id,kind,device_id,local_revision,snapshot,wire)
        VALUES (?1,?2,?3,?4,?5,?6,?7)",
        params![
            id_string(operation_id),
            id_string(id),
            kind,
            id_string(device),
            pending.revision as i64,
            serde_json::to_string(&snapshot)?,
            wire
        ],
    )?;
    Ok(
        json!({"operation_id":operation_id,"wire":std::str::from_utf8(&wire).map_err(|_|Error::Storage)?}),
    )
}

fn acknowledge(
    db: &Connection,
    account: Uuid,
    material: &Material,
    frozen: &Frozen,
    revision: u64,
) -> Result<()> {
    verify_frozen(account, material, frozen)?;
    if frozen.superseded.is_some()
        || revision <= frozen.operation.base_revision
        || revision > i64::MAX as u64
    {
        return Err(Error::Ack);
    }
    if let Some(ack) = frozen.ack {
        if ack != revision {
            return Err(Error::Ack);
        }
        return Ok(());
    }
    let id = frozen.operation.record_id;
    let prior = known(db, id)?;
    if prior.as_ref().map_or(0, |(rev, _)| *rev) != frozen.operation.base_revision {
        return Err(Error::History);
    }
    let used: bool = db.query_row(
        "SELECT EXISTS(SELECT 1 FROM w8_received WHERE revision=?1 AND operation_id<>?2)",
        params![revision as i64, id_string(frozen.operation.operation_id)],
        |r| r.get(0),
    )?;
    if used {
        return Err(Error::History);
    }
    put_known(db, revision, &frozen.snapshot)?;
    db.execute(
        "UPDATE w8_staged SET ack_revision=?1 WHERE operation_id=?2",
        params![revision as i64, id_string(frozen.operation.operation_id)],
    )?;
    if let Some(pending) = pending_row(db, id)? {
        if pending.revision == frozen.snapshot.revision
            && pending.record(frozen.device, prior.as_ref().map(|(_, r)| r)) == frozen.snapshot
        {
            clear_pending(db, id)?;
        }
    }
    Ok(())
}
fn ack(
    db: &Connection,
    account: Uuid,
    material: &Material,
    request: &Value,
    body: &[u8],
) -> Result<Value> {
    if body.is_empty() || body.len() > crate::client::MAX_ACK_BYTES {
        return Err(Error::Ack);
    }
    let change: Change = serde_json::from_slice(body).map_err(|_| Error::Ack)?;
    let kind = kind_value(request)?;
    let device = uuid_value(request, "device_id")?;
    let op = uuid_value(request, "operation_id")?;
    let frozen = frozen_by(db, op)?.ok_or(Error::Ack)?;
    if change.account_id != account
        || change.device_id != device
        || !is_publisher(db, &frozen, device)?
        || change.operation != frozen.operation
        || change.operation.operation_id != op
        || change.operation.kind != kind
    {
        return Err(Error::Ack);
    }
    acknowledge(db, account, material, &frozen, change.revision)?;
    Ok(json!({"revision":change.revision}))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ScopedPage {
    kind: u8,
    after: u64,
    next_cursor: u64,
    head: u64,
    #[serde(deserialize_with = "crate::bounded_changes")]
    changes: Vec<Change>,
}

/// Scoped history uses per-class ordinals for cursor continuity, and keeps the
/// original global revisions for record causality. The unchanged shared
/// authentication function must verify every ciphertext before any data write.
fn verified_page(
    account: Uuid,
    material: &Material,
    kind: u8,
    after: u64,
    bytes: &[u8],
) -> Result<(u64, u64, Vec<RemoteRecord>)> {
    if bytes.len() > crate::MAX_PAGE {
        return Err(crate::Error::Invalid.into());
    }
    let page: ScopedPage = serde_json::from_slice(bytes).map_err(|_| crate::Error::Invalid)?;
    if page.kind != kind
        || page.after != after
        || page.head > i64::MAX as u64
        || after.checked_add(page.changes.len() as u64) != Some(page.next_cursor)
        || page.next_cursor > page.head
        || (page.changes.is_empty() && page.head != after)
    {
        return Err(crate::Error::Invalid.into());
    }
    let mut last = 0;
    for change in &page.changes {
        if change.account_id != account
            || change.device_id.is_nil()
            || change.revision <= last
            || change.revision > i64::MAX as u64
            || change.operation.kind != kind
            || change.operation.base_revision >= change.revision
        {
            return Err(crate::Error::Invalid.into());
        }
        change
            .operation
            .to_wire()
            .map_err(|_| crate::Error::Invalid)?;
        last = change.revision;
    }
    let verified = authenticate_changes(account, page.changes, |key_id| {
        (key_id == material.key_id).then_some(&material.key)
    })?;
    for change in &verified {
        let record = &change.record;
        if record.id.is_nil()
            || record.device_id.is_nil()
            || record.revision == 0
            || record.revision > i64::MAX as u64
        {
            return Err(crate::Error::Invalid.into());
        }
        record
            .content
            .validate()
            .map_err(|_| crate::Error::Invalid)?;
    }
    Ok((page.next_cursor, page.head, verified))
}
fn projected_content(content: &Content) -> (String, String) {
    match content {
        Content::Dictionary { code, text, .. } => (code.replace('\'', ""), text.clone()),
        Content::Snippet { code, text, .. } => (code.clone(), text.clone()),
        Content::Favorite { text, .. } | Content::Clipboard { text, .. } => {
            (String::new(), text.clone())
        }
        _ => unreachable!("validated class"),
    }
}
fn equal_projection(local: &Pending, remote: &Record) -> bool {
    local.deleted == remote.deleted
        && (local.kind != 5 || local.content == remote.content)
        && projected_content(&local.content) == projected_content(&remote.content)
}
fn same_id_other_kind(db: &Connection, id: Uuid, kind: u8) -> Result<bool> {
    Ok(db.query_row(
        "SELECT EXISTS(SELECT 1 FROM library_records WHERE id=?1 AND kind<>?2)
        OR EXISTS(SELECT 1 FROM library_snippets WHERE id=?1 AND ?2<>'snippet')",
        params![id_string(id), kind_name(kind)],
        |r| r.get(0),
    )?)
}
fn collision(db: &Connection, record: &Record) -> Result<Option<Uuid>> {
    if record.deleted || record.content.kind() != 1 {
        return Ok(None);
    }
    let (code, text) = projected_content(&record.content);
    let id: Option<String> = db
        .query_row(
            "SELECT id FROM library_records WHERE kind='word' AND learned=0 AND code=?1 AND text=?2 AND id<>?3",
            params![code, text, id_string(record.id)],
            |r| r.get(0),
        )
        .optional()?;
    id.map(|id| Uuid::parse_str(&id).map_err(|_| Error::History))
        .transpose()
}

/// A local auto-learned word may share the remote manual word's semantic
/// key. Keep the learned row and evidence untouched. The known remote manual
/// word is re-projected when its local-only blocker disappears.
fn learned_collision(db: &Connection, record: &Record) -> Result<bool> {
    if record.content.kind() != 1 {
        return Ok(false);
    }
    let (code, text) = projected_content(&record.content);
    Ok(db.query_row(
        "SELECT EXISTS(SELECT 1 FROM library_records WHERE kind='word' AND learned=1 AND
        (id=?1 OR (code=?2 AND text=?3)))",
        params![id_string(record.id), code, text],
        |r| r.get(0),
    )?)
}
fn restore_unblocked_manual(db: &Connection) -> Result<usize> {
    let rows = db
        .prepare(
            "SELECT k.body FROM w8_learning_shadows shadows JOIN w8_known k ON k.id=shadows.id WHERE k.kind=1
        AND NOT json_extract(k.body,'$.deleted')
        AND NOT EXISTS(SELECT 1 FROM w8_pending p WHERE p.id=k.id)
        AND NOT EXISTS(SELECT 1 FROM w8_conflicts c WHERE c.id=k.id OR c.local_id=k.id)
        AND NOT EXISTS(SELECT 1 FROM library_records r WHERE r.id=k.id OR
             (r.kind='word' AND r.code=replace(json_extract(k.body,'$.content.code'),char(39),'')
              AND r.text=json_extract(k.body,'$.content.text')))
        ORDER BY k.revision LIMIT 100",
        )?
        .query_map([], |r| r.get::<_, String>(0))?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    let mut count = 0;
    for body in rows {
        let record: Record = serde_json::from_str(&body)?;
        record.content.validate().map_err(|_| Error::History)?;
        // Two remote identities might have the same semantic key.
        if collision(db, &record)?.is_none() {
            project(db, &record)?;
            count += 1;
        }
    }
    Ok(count)
}

fn project(db: &Connection, record: &Record) -> Result<()> {
    let id = id_string(record.id);
    let kind = record.content.kind();
    if same_id_other_kind(db, record.id, kind)? {
        return Err(Error::History);
    }
    let table = record_table(kind);
    let revision = zapime_data::windows::next_revision(db)?;
    let shadow = kind == 1 && !record.deleted && learned_collision(db, record)?;
    if record.deleted || shadow {
        let manual = if kind == 1 { " AND learned=0" } else { "" };
        db.execute(
            &format!("DELETE FROM {table} WHERE id=?1 AND kind=?2{manual}"),
            params![id, kind_name(kind)],
        )?;
        if shadow {
            db.execute(
                "INSERT OR IGNORE INTO w8_learning_shadows VALUES (?1)",
                [&id],
            )?;
        } else if kind == 1 {
            db.execute("DELETE FROM w8_learning_shadows WHERE id=?1", [&id])?;
        }
        return Ok(());
    }
    if kind == 1 {
        db.execute("DELETE FROM w8_learning_shadows WHERE id=?1", [&id])?;
    }
    let (code, text) = projected_content(&record.content);
    let created = now_ms()?;
    if kind == 1 {
        if local_row(db, kind, record.id)?.is_none() {
            let count: u64 = db.query_row(
                "SELECT count(*) FROM library_records WHERE kind='word'",
                [],
                |r| sql_u64(r, 0),
            )?;
            if count >= 100_000 {
                return Err(Error::Storage);
            }
        }
        // Preserve exclusively local recency, pin and confirmation evidence on
        // identical words. Changing the text/code cannot inherit that evidence.
        db.execute("INSERT INTO library_records(id,rev,kind,text,code,spelling,created)
            VALUES (?1,?2,'word',?3,?4,?4,?5)
            ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,
                pinned=CASE WHEN code=excluded.code AND text=excluded.text THEN pinned ELSE 0 END,
                learned=CASE WHEN code=excluded.code AND text=excluded.text THEN learned ELSE 0 END,
                used=CASE WHEN code=excluded.code AND text=excluded.text THEN used ELSE 0 END,
                confirmations=CASE WHEN code=excluded.code AND text=excluded.text THEN confirmations ELSE 0 END,
                confirmed=CASE WHEN code=excluded.code AND text=excluded.text THEN confirmed ELSE 0 END,
                spelling=CASE WHEN code=excluded.code THEN spelling ELSE excluded.spelling END,
                code=excluded.code,text=excluded.text",params![id,revision,text,code,created])?;
    } else if kind == 3 {
        db.execute("INSERT INTO library_snippets(id,rev,text,code,spelling,created) VALUES (?1,?2,?3,?4,?4,?5)
            ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,text=excluded.text,code=excluded.code,spelling=excluded.spelling",
            params![id,revision,text,code,created])?;
    } else if let Content::Clipboard {
        expires_at_ms,
        pinned,
        ..
    } = &record.content
    {
        db.execute("INSERT INTO library_records(id,rev,kind,text,created,expires,pinned) VALUES (?1,?2,'clip',?3,?4,?5,?6)
        ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,text=excluded.text,expires=excluded.expires,pinned=excluded.pinned",params![id,revision,text,created,i64::try_from(*expires_at_ms).map_err(|_| Error::Invalid)?,pinned])?;
    } else {
        db.execute("INSERT INTO library_records(id,rev,kind,text,created,origin) VALUES (?1,?2,'favorite',?3,?4,?5)
            ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,text=excluded.text",
            params![id,revision,text,created,format!("w8:{id}")])?;
    }
    Ok(())
}
fn suppress(db: &Connection, on: bool) -> Result<()> {
    if db.execute("UPDATE w8_control SET suppress=?1", [on])? != 1 {
        return Err(Error::Storage);
    }
    Ok(())
}
fn save_conflict(
    db: &Connection,
    local: &Pending,
    remote: &RemoteRecord,
    prior: Option<&Record>,
) -> Result<()> {
    let local_record = local.record(prior.map_or(Uuid::nil(), |r| r.device_id), prior);
    db.execute("INSERT INTO w8_conflicts(id,kind,local_id,version,local_snapshot,remote_snapshot,remote_revision,remote_device_id)
        VALUES (?1,?2,?3,1,?4,?5,?6,?7)
        ON CONFLICT(id) DO UPDATE SET version=version+1,local_id=excluded.local_id,local_snapshot=excluded.local_snapshot,
        remote_snapshot=excluded.remote_snapshot,remote_revision=excluded.remote_revision,remote_device_id=excluded.remote_device_id",
        params![id_string(remote.record.id),remote.operation.kind,id_string(local.id),
        serde_json::to_string(&local_record)?,serde_json::to_string(&remote.record)?,remote.revision as i64,id_string(remote.publisher_id)])?;
    Ok(())
}
fn pull(
    db: &Connection,
    account: Uuid,
    material: &Material,
    kind: u8,
    after: u64,
    verified: (u64, u64, Vec<RemoteRecord>),
) -> Result<Value> {
    let (next, head, records) = verified;
    let (cursor, mut last): (u64, u64) = db.query_row(
        "SELECT ordinal,last_revision FROM w8_cursors WHERE kind=?1",
        [kind],
        |r| Ok((sql_u64(r, 0)?, sql_u64(r, 1)?)),
    )?;
    if cursor != after {
        return Err(Error::Cursor);
    }
    let mut applied = 0;
    let mut echoed = 0;
    let mut conflicts = 0;
    suppress(db, true)?;
    for change in records {
        let op = &change.operation;
        let id = change.record.id;
        if change.revision <= last || same_id_other_kind(db, id, kind)? {
            return Err(Error::History);
        }
        last = change.revision;
        let previous: Option<(u64, u8)> = db
            .query_row(
                "SELECT revision,kind FROM w8_pull_versions WHERE id=?1",
                [id_string(id)],
                |r| Ok((sql_u64(r, 0)?, r.get(1)?)),
            )
            .optional()?;
        if previous.is_some_and(|(_, k)| k != kind)
            || previous.map_or(0, |(r, _)| r) != op.base_revision
        {
            return Err(Error::History);
        }
        let receipt_used: bool = db.query_row(
            "SELECT EXISTS(SELECT 1 FROM w8_received WHERE operation_id=?1 OR revision=?2)
            OR EXISTS(SELECT 1 FROM w8_staged WHERE ack_revision=?2 AND operation_id<>?1)",
            params![id_string(op.operation_id), change.revision as i64],
            |r| r.get(0),
        )?;
        if receipt_used {
            return Err(Error::History);
        }
        let prior = known(db, id)?;
        if prior
            .as_ref()
            .is_some_and(|(_, r)| r.content.kind() != kind)
        {
            return Err(Error::History);
        }
        if let Some(frozen) = frozen_by(db, op.operation_id)? {
            if frozen.operation != *op
                || frozen.snapshot != change.record
                || !is_publisher(db, &frozen, change.publisher_id)?
            {
                return Err(Error::History);
            }
            acknowledge(db, account, material, &frozen, change.revision)?;
            echoed += 1;
        } else if prior
            .as_ref()
            .is_none_or(|(revision, _)| change.revision > *revision)
        {
            if prior.as_ref().map_or(0, |(revision, _)| *revision) != op.base_revision {
                return Err(Error::History);
            }
            // A different authenticated successor at this exact local base
            // proves the previous frozen operation cannot have been accepted.
            // Keep its bytes/audit, remove only its active status.
            if let Some(frozen) = active(db, kind)?.filter(|f| f.operation.record_id == id) {
                verify_frozen(account, material, &frozen)?;
                if frozen.operation.base_revision >= change.revision {
                    return Err(Error::History);
                }
                db.execute(
                    "UPDATE w8_staged SET superseded_revision=?1 WHERE operation_id=?2",
                    params![
                        change.revision as i64,
                        id_string(frozen.operation.operation_id)
                    ],
                )?;
            }
            let pending = pending_row(db, id)?;
            let existing_conflict: Option<String> = db
                .query_row(
                    "SELECT local_id FROM w8_conflicts WHERE id=?1",
                    [id_string(id)],
                    |r| r.get(0),
                )
                .optional()?;
            let local = if let Some(local_id) = &existing_conflict {
                let local_id = Uuid::parse_str(local_id).map_err(|_| Error::History)?;
                pending_row(db, local_id)?.or(local_row(db, kind, local_id)?)
            } else if let Some(pending) = pending {
                Some(pending)
            } else if let Some(colliding) = collision(db, &change.record)? {
                pending_row(db, colliding)?.or(local_row(db, kind, colliding)?)
            } else {
                None
            };
            if let Some(local) = local {
                if local.id == id
                    && equal_projection(&local, &change.record)
                    && existing_conflict.is_none()
                {
                    clear_pending(db, id)?;
                } else {
                    let local_prior = known(db, local.id)?;
                    save_conflict(db, &local, &change, local_prior.as_ref().map(|(_, r)| r))?;
                    conflicts += 1;
                }
            } else {
                project(db, &change.record)?;
                applied += 1;
            }
            put_known(db, change.revision, &change.record)?;
        }
        db.execute(
            "INSERT INTO w8_received(operation_id,revision,kind) VALUES (?1,?2,?3)",
            params![id_string(op.operation_id), change.revision as i64, kind],
        )?;
        db.execute(
            "INSERT INTO w8_pull_versions(id,revision,kind) VALUES (?1,?2,?3)
            ON CONFLICT(id) DO UPDATE SET revision=excluded.revision",
            params![id_string(id), change.revision as i64, kind],
        )?;
    }
    if kind == 1 {
        applied += restore_unblocked_manual(db)?;
    }
    suppress(db, false)?;
    db.execute("UPDATE w8_cursors SET ordinal=?1,last_revision=?2,ready=CASE WHEN ?1=?3 THEN 1 ELSE ready END WHERE kind=?4",
        params![next as i64,last as i64,head as i64,kind])?;
    Ok(json!({"cursor":next,"head":head,"applied":applied,"echoed":echoed,"conflicts":conflicts}))
}

struct Conflict {
    id: Uuid,
    kind: u8,
    local: Pending,
    local_view: Record,
    version: u64,
    remote: Record,
    remote_revision: u64,
    remote_device_id: Uuid,
}
fn find_conflict(db: &Connection, id: Uuid, kind: u8) -> Result<Option<Conflict>> {
    type Row = (String, u64, String, String, u64, String);
    let row:Option<Row>=db.query_row("SELECT local_id,version,local_snapshot,remote_snapshot,remote_revision,remote_device_id
        FROM w8_conflicts WHERE id=?1 AND kind=?2",params![id_string(id),kind],
        |r|Ok((r.get(0)?,sql_u64(r,1)?,r.get(2)?,r.get(3)?,sql_u64(r,4)?,r.get(5)?))).optional()?;
    row.map(
        |(local_id, version, local_snapshot, remote_snapshot, remote_revision, device)| {
            let local_id = Uuid::parse_str(&local_id).map_err(|_| Error::History)?;
            let stored: Record = serde_json::from_str(&local_snapshot)?;
            let local = pending_row(db, local_id)?
                .or(local_row(db, kind, local_id)?)
                .unwrap_or(Pending {
                    id: local_id,
                    kind,
                    revision: stored.revision,
                    deleted: true,
                    content: stored.content.clone(),
                });
            let prior = known(db, local_id)?;
            let local_view = local.record(stored.device_id, prior.as_ref().map(|(_, r)| r));
            Ok(Conflict {
                id,
                kind,
                local,
                local_view,
                version,
                remote: serde_json::from_str(&remote_snapshot)?,
                remote_revision,
                remote_device_id: Uuid::parse_str(&device).map_err(|_| Error::History)?,
            })
        },
    )
    .transpose()
}
fn list_conflicts(db: &Connection, kind: u8) -> Result<Value> {
    let total: u64 = db.query_row(
        "SELECT count(*) FROM w8_conflicts WHERE kind=?1",
        [kind],
        |r| sql_u64(r, 0),
    )?;
    let mut rows = Vec::new();
    let ids = db
        .prepare("SELECT id FROM w8_conflicts WHERE kind=?1 ORDER BY remote_revision,id LIMIT 100")?
        .query_map([kind], |r| r.get::<_, String>(0))?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    for id in ids {
        let item = find_conflict(db, Uuid::parse_str(&id).map_err(|_| Error::History)?, kind)?
            .ok_or(Error::History)?;
        rows.push(json!({"id":item.id,"kind":item.kind,"record_id":item.remote.id,
            "version":item.version,"local":item.local_view,"remote":item.remote,
            "local_revision":item.local.revision,"remote_revision":item.remote_revision,"remote_device_id":item.remote_device_id}));
    }
    Ok(json!({"rows":rows,"total":total}))
}
fn tombstone(db: &Connection, record: &Record) -> Result<()> {
    let mut deleted = record.clone();
    deleted.deleted = true;
    project(db, &deleted)?;
    let revision = zapime_data::windows::next_revision(db)?;
    stash_pending(
        db,
        &Pending {
            id: record.id,
            kind: record.content.kind(),
            revision: revision as u64,
            deleted: true,
            content: record.content.clone(),
        },
    )
}
fn enqueue_projected(db: &Connection, record: &Record) -> Result<()> {
    project(db, record)?;
    let row = local_row(db, record.content.kind(), record.id)?.ok_or(Error::History)?;
    stash_pending(
        db,
        &Pending {
            content: record.content.clone(),
            ..row
        },
    )
}
fn resolve(db: &Connection, request: &Value) -> Result<Value> {
    let kind = kind_value(request)?;
    let id = uuid_value(request, "id")?;
    let version = integer(request, "version")?;
    let choice = request["choice"].as_str().ok_or(Error::Invalid)?;
    if !matches!(choice, "local" | "remote" | "both") {
        return Err(Error::Choice);
    }
    let conflict = find_conflict(db, id, kind)?.ok_or(Error::Stale)?;
    if conflict.version != version
        || known(db, id)? != Some((conflict.remote_revision, conflict.remote.clone()))
    {
        return Err(Error::Stale);
    }
    if active(db, kind)?
        .is_some_and(|f| f.operation.record_id == conflict.local.id || f.operation.record_id == id)
    {
        return Err(Error::Stale);
    }
    let local_id = conflict.local.id;
    let mut copy = None;
    suppress(db, true)?;
    match choice {
        "local" => {
            if local_id == id {
                // The next request is a new UUID against the verified remote base.
                stash_pending(db, &conflict.local)?;
            } else if !conflict.remote.deleted {
                tombstone(db, &conflict.remote)?;
            }
        }
        "remote" => {
            if local_id != id {
                if known(db, local_id)?.is_some_and(|(_, r)| !r.deleted) {
                    tombstone(db, &conflict.local_view)?;
                } else {
                    let mut deleted = conflict.local_view.clone();
                    deleted.deleted = true;
                    project(db, &deleted)?;
                    clear_pending(db, local_id)?;
                }
            }
            clear_pending(db, id)?;
            if collision(db, &conflict.remote)?.is_some() {
                return Err(Error::Duplicate);
            }
            project(db, &conflict.remote)?;
        }
        "both" => {
            if conflict.local.deleted
                || conflict.remote.deleted
                || local_id != id
                || (kind == 1 && equal_projection(&conflict.local, &conflict.remote))
            {
                return Err(Error::Choice);
            }
            stash_pending(db, &conflict.local)?;
            let mut duplicate = conflict.remote.clone();
            duplicate.id = Uuid::new_v4();
            if let Content::Snippet { code, .. } = &mut duplicate.content {
                // A no-code conflict copy is a local row only. Adding a
                // shortcut via repair/edit is the first event that queues it.
                code.clear();
                project(db, &duplicate)?;
            } else {
                if collision(db, &duplicate)?.is_some() {
                    return Err(Error::Duplicate);
                }
                enqueue_projected(db, &duplicate)?;
            }
            copy = Some(duplicate.id);
        }
        _ => unreachable!("validated choice"),
    }
    db.execute("DELETE FROM w8_conflicts WHERE id=?1", [id_string(id)])?;
    db.execute(
        "UPDATE w8_conflicts SET version=version+1 WHERE local_id=?1 OR local_id=?2",
        params![id_string(local_id), id_string(id)],
    )?;
    suppress(db, false)?;
    Ok(json!({"resolved":true,"copy_id":copy}))
}
fn copies(db: &Connection) -> Result<Value> {
    let rows=db.prepare("SELECT id,rev,text FROM library_snippets WHERE code='' ORDER BY created DESC,id LIMIT 100")?
        .query_map([],|r|Ok(json!({"id":r.get::<_,String>(0)?,"rev":sql_u64(r,1)?,"text":r.get::<_,String>(2)?})))?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    let total: u64 = db.query_row(
        "SELECT count(*) FROM library_snippets WHERE code=''",
        [],
        |r| sql_u64(r, 0),
    )?;
    Ok(json!({"rows":rows,"total":total}))
}
fn repair(db: &Connection, request: &Value) -> Result<Value> {
    let id = uuid_value(request, "id")?;
    let revision = integer(request, "rev")?;
    let code = zapime_data::windows::shortcut_code(request["code"].as_str().ok_or(Error::Invalid)?)
        .map_err(|_| Error::Invalid)?;
    let next = zapime_data::windows::next_revision(db)?;
    if db.execute(
        "UPDATE library_snippets SET code=?1,spelling=?1,rev=?2 WHERE id=?3 AND rev=?4 AND code=''",
        params![code, next, id_string(id), revision as i64],
    )? != 1
    {
        return Err(Error::Stale);
    }
    Ok(json!({"id":id,"rev":next}))
}
fn status(db: Option<&Connection>) -> Result<Value> {
    let mut kinds = Vec::new();
    for kind in KINDS {
        let (cursor, pending, conflicts, frozen, ready) = if let Some(db) = db {
            db.query_row("SELECT ordinal,(SELECT count(*) FROM w8_pending WHERE kind=?1),
                (SELECT count(*) FROM w8_conflicts WHERE kind=?1),
                (SELECT count(*) FROM w8_staged WHERE kind=?1 AND ack_revision IS NULL AND superseded_revision IS NULL),ready
                FROM w8_cursors WHERE kind=?1",[kind],
                |r|Ok((sql_u64(r,0)?,sql_u64(r,1)?,sql_u64(r,2)?,sql_u64(r,3)?,r.get::<_,bool>(4)?)))?
        } else {
            (0, 0, 0, 0, false)
        };
        kinds.push(json!({"kind":kind,"cursor":cursor,"pending":pending,"conflicts":conflicts,"frozen":frozen,"ready":ready}));
    }
    Ok(json!({"bound":db.is_some(),"kinds":kinds}))
}

/// Called by the dedicated Windows sync executable. The HTTP body is passed
/// separately as exact bytes; this layer never sends an HTTP request.
pub fn handle(
    root: &Path,
    account: Uuid,
    material: &Material,
    request: &Value,
    body: &[u8],
) -> Result<Value> {
    if !root.is_absolute() {
        return Err(Error::Invalid);
    }
    material.validate(account).map_err(|_| Error::Binding)?;
    check_account(root, account)?;
    let op = request["op"].as_str().ok_or(Error::Invalid)?;
    let path = root.join("library.sqlite3");
    if op == "bind" {
        fs::create_dir_all(root).map_err(|_| Error::Storage)?;
    } else if !path.is_file() {
        return if op == "status" {
            status(None)
        } else {
            Err(Error::Binding)
        };
    }
    let verified = if op == "pull" {
        Some(verified_page(
            account,
            material,
            kind_value(request)?,
            integer(request, "after")?,
            body,
        )?)
    } else {
        None
    };
    let mut db = zapime_data::windows::open_library(&path, Duration::from_millis(200))?;
    let tx = db.transaction_with_behavior(TransactionBehavior::Immediate)?;
    let result = if op == "bind" {
        init(&tx, account, material)?;
        status(Some(&tx))?
    } else if op == "status" && prior_binding(&tx)?.is_none() {
        status(None)?
    } else {
        require_binding(&tx, account, material)?;
        enable_clipboard(&tx)?;
        match op {
            "status" => status(Some(&tx))?,
            "stage" => stage(
                &tx,
                account,
                material,
                kind_value(request)?,
                uuid_value(request, "device_id")?,
                request.get("replaces"),
            )?,
            "ack" => ack(&tx, account, material, request, body)?,
            "pull" => pull(
                &tx,
                account,
                material,
                kind_value(request)?,
                integer(request, "after")?,
                verified.ok_or(Error::Invalid)?,
            )?,
            "conflicts" => list_conflicts(&tx, kind_value(request)?)?,
            "resolve" => resolve(&tx, request)?,
            "copies" => copies(&tx)?,
            "repair_snippet" => repair(&tx, request)?,
            _ => return Err(Error::Invalid),
        }
    };
    tx.commit()?;
    Ok(result)
}
