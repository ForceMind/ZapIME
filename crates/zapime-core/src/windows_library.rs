// SPDX-License-Identifier: GPL-3.0-only
//! Windows-only local personal dictionary and clipboard storage.
use rusqlite::{params, Connection, OptionalExtension, TransactionBehavior};
use serde_json::{json, Value};
use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use uuid::Uuid;

const TTL_MS: i64 = 7 * 24 * 60 * 60 * 1_000;
const MAX_WORDS: i64 = 100_000;
const MAX_PAGE: i64 = 100;
#[cfg(test)]
const APPLICATION_ID: i64 = 0x5a_41_50_57;
const CONFIRMATION_LIMIT: i64 = 8;
const CONFIRMATION_THRESHOLD: i64 = 3;
const CONFIRMATION_DECAY_MS: i64 = 7 * 24 * 60 * 60 * 1_000;
const TRIAL_MS: i64 = 7 * 24 * 60 * 60 * 1_000;
const DATABASE_WAIT: Duration = Duration::from_millis(30);

type Result<T> = std::result::Result<T, &'static str>;

trait StorageError<T> {
    fn storage(self) -> Result<T>;
}

impl<T> StorageError<T> for rusqlite::Result<T> {
    fn storage(self) -> Result<T> {
        self.map_err(|_| "storage")
    }
}

struct Library {
    path: PathBuf,
    db: Connection,
}

struct Undo {
    path: PathBuf,
    token: String,
    version: i64,
    before: Vec<Record>,
    inserted: Option<String>,
    created: Instant,
}

thread_local! {
    static LIBRARY: RefCell<Option<Library>> = const { RefCell::new(None) };
}

static UNDO: Mutex<Option<Undo>> = Mutex::new(None);

#[cfg(test)]
const SCHEMA: &str = "
    CREATE TABLE library_state(version INTEGER NOT NULL CHECK(version >= 0));
    INSERT INTO library_state VALUES (0);
    CREATE TABLE library_records (
        id TEXT PRIMARY KEY,
        rev INTEGER NOT NULL,
        kind TEXT NOT NULL CHECK(kind IN ('word', 'clip', 'favorite')),
        text TEXT NOT NULL,
        code TEXT NOT NULL DEFAULT '',
        spelling TEXT NOT NULL DEFAULT '',
        learned INTEGER NOT NULL DEFAULT 0,
        pinned INTEGER NOT NULL DEFAULT 0,
        expires INTEGER NOT NULL DEFAULT 0,
        created INTEGER NOT NULL,
        used INTEGER NOT NULL DEFAULT 0,
        origin TEXT NOT NULL DEFAULT ''
    );
    CREATE INDEX library_category ON library_records(kind,pinned DESC,created DESC,id);
    CREATE INDEX library_recent ON library_records(kind,used DESC,id);
    CREATE INDEX library_expiry ON library_records(expires) WHERE expires > 0;
    CREATE UNIQUE INDEX library_word ON library_records(code,text) WHERE kind='word';
    CREATE UNIQUE INDEX library_top ON library_records(code) WHERE kind='word' AND pinned=1;
    CREATE UNIQUE INDEX library_origin ON library_records(origin) WHERE kind='favorite';
";

// History and provisional words stay outside the table observed by sync.
const LOCAL_SCHEMA: &str = "
    CREATE TABLE IF NOT EXISTS library_word_trials (
        id TEXT PRIMARY KEY, rev INTEGER NOT NULL, kind TEXT NOT NULL CHECK(kind='word'),
        text TEXT NOT NULL, code TEXT NOT NULL, spelling TEXT NOT NULL,
        learned INTEGER NOT NULL CHECK(learned=1), pinned INTEGER NOT NULL CHECK(pinned=0),
        expires INTEGER NOT NULL, created INTEGER NOT NULL, used INTEGER NOT NULL,
        origin TEXT NOT NULL, confirmations INTEGER NOT NULL CHECK(confirmations BETWEEN 1 AND 2),
        confirmed INTEGER NOT NULL, UNIQUE(code,text)
    );
    CREATE INDEX IF NOT EXISTS library_trial_expiry ON library_word_trials(expires);
    CREATE TABLE IF NOT EXISTS library_local_history (
        id TEXT PRIMARY KEY, rev INTEGER NOT NULL, text TEXT NOT NULL,
        pinned INTEGER NOT NULL DEFAULT 0, expires INTEGER NOT NULL, created INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS library_history_created ON library_local_history(created DESC,id);
    CREATE INDEX IF NOT EXISTS library_history_expiry ON library_local_history(expires);
    CREATE INDEX IF NOT EXISTS library_clip_origin ON library_records(origin) WHERE kind='clip';
    CREATE VIEW IF NOT EXISTS library_local_clips AS
        SELECT id,rev,'clip' AS kind,text,'' AS code,'' AS spelling,0 AS learned,pinned,expires,
               created,0 AS used,'' AS origin,0 AS confirmations,0 AS confirmed
          FROM library_local_history;
";

const FIELDS: &str = "r.id,r.rev,r.kind,r.text,r.code,r.spelling,r.learned,r.pinned,r.expires,r.created,r.used,r.origin,r.confirmations,r.confirmed";
const PREVIEW_FIELDS: &str = "r.id,r.rev,r.kind,substr(r.text,1,100),r.code,r.spelling,r.learned,r.pinned,r.expires,r.created,r.used,r.origin,r.confirmations,r.confirmed";
const FAVORITE: &str =
    "COALESCE((SELECT f.id FROM library_records f WHERE f.kind='favorite' AND f.origin=r.id),'')";

#[derive(Clone)]
struct Record {
    id: String,
    rev: i64,
    kind: String,
    text: String,
    code: String,
    spelling: String,
    learned: bool,
    pinned: bool,
    expires: i64,
    created: i64,
    used: i64,
    origin: String,
    local: bool,
    confirmations: i64,
    confirmed: i64,
}

impl Record {
    fn new(kind: &str, text: &str, rev: i64, now: i64) -> Self {
        Self {
            id: Uuid::new_v4().to_string(),
            rev,
            kind: kind.into(),
            text: text.into(),
            code: String::new(),
            spelling: String::new(),
            learned: false,
            pinned: false,
            expires: if kind == "clip" { now + TTL_MS } else { 0 },
            created: now,
            used: 0,
            origin: String::new(),
            local: false,
            confirmations: 0,
            confirmed: 0,
        }
    }

    fn read(row: &rusqlite::Row<'_>) -> rusqlite::Result<Self> {
        Ok(Self {
            id: row.get(0)?,
            rev: row.get(1)?,
            kind: row.get(2)?,
            text: row.get(3)?,
            code: row.get(4)?,
            spelling: row.get(5)?,
            learned: row.get(6)?,
            pinned: row.get(7)?,
            expires: row.get(8)?,
            created: row.get(9)?,
            used: row.get(10)?,
            origin: row.get(11)?,
            local: false,
            confirmations: row.get(12)?,
            confirmed: row.get(13)?,
        })
    }

    fn json(&self, favorite: String) -> Value {
        json!({
            "id": self.id, "rev": self.rev, "kind": self.kind, "text": self.text,
            "code": self.code, "spelling": self.spelling, "learned": self.learned,
            "pinned": self.pinned, "favorite": favorite, "expires": self.expires,
            "created": self.created, "used": self.used, "local": self.local
        })
    }

    fn write(&self, db: &Connection) -> Result<()> {
        if self.local && self.kind == "clip" {
            db.execute(
                "INSERT INTO library_local_history(id,rev,text,pinned,expires,created)
                 VALUES (?1,?2,?3,?4,?5,?6)
                 ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,text=excluded.text,pinned=excluded.pinned",
                params![self.id, self.rev, self.text, self.pinned, self.expires, self.created],
            )
            .storage()?;
            return Ok(());
        }
        let table = if self.local {
            "library_word_trials"
        } else if self.kind == "snippet" {
            "library_snippets"
        } else {
            "library_records"
        };
        db.execute(
            &format!("INSERT INTO {table}
                (id,rev,kind,text,code,spelling,learned,pinned,expires,created,used,origin,confirmations,confirmed)
             VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14)
             ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,text=excluded.text,
                 code=excluded.code,spelling=excluded.spelling,pinned=excluded.pinned,
                 used=excluded.used,confirmations=excluded.confirmations,confirmed=excluded.confirmed"),
            params![
                self.id,
                self.rev,
                self.kind,
                self.text,
                self.code,
                self.spelling,
                self.learned,
                self.pinned,
                self.expires,
                self.created,
                self.used,
                self.origin,
                self.confirmations,
                self.confirmed
            ],
        )
        .storage()?;
        if !self.local && self.kind == "word" {
            db.execute(
                "DELETE FROM library_word_trials WHERE code=?1 AND text=?2",
                params![self.code, self.text],
            )
            .storage()?;
        }
        Ok(())
    }

    fn exact_confirmations(&self, now: i64) -> i64 {
        let elapsed = now.saturating_sub(self.confirmed).max(0);
        (self.confirmations.min(CONFIRMATION_LIMIT) - elapsed / CONFIRMATION_DECAY_MS).max(0)
    }
}

fn now_ms() -> Result<i64> {
    let millis = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_err(|_| "storage")?
        .as_millis();
    i64::try_from(millis)
        .ok()
        .filter(|n| *n <= i64::MAX - TTL_MS)
        .ok_or("storage")
}

fn string<'a>(request: &'a Value, key: &str) -> Result<&'a str> {
    request[key].as_str().ok_or("invalid")
}

fn number(request: &Value, key: &str) -> Result<i64> {
    request[key].as_i64().filter(|n| *n >= 0).ok_or("invalid")
}

fn word(value: &str) -> Result<&str> {
    let value = value.trim();
    if value.is_empty() || !value.chars().take(65).all(|c| {
        matches!(c as u32, 0x3400..=0x4dbf | 0x4e00..=0x9fff | 0xf900..=0xfaff | 0x20000..=0x3347f)
    }) || value.chars().count() > 64 {
        return Err("invalid");
    }
    Ok(value)
}

fn pinyin(value: &str) -> Result<(String, String)> {
    if value.len() > 128 || !value.bytes().all(|b| b.is_ascii_alphabetic() || b == b' ') {
        return Err("invalid");
    }
    let spelling = value
        .split_ascii_whitespace()
        .collect::<Vec<_>>()
        .join(" ")
        .to_ascii_lowercase();
    if spelling.is_empty() {
        return Err("invalid");
    }
    Ok((spelling.replace(' ', ""), spelling))
}

fn clip_text(value: &str) -> Result<&str> {
    if value.trim().is_empty()
        || value.contains('\0')
        || value.encode_utf16().take(8193).count() > 8192
    {
        return Err("invalid");
    }
    let parts = value.trim();
    let digits = parts
        .chars()
        .filter(|c| c.is_ascii_digit() || ('０'..='９').contains(c))
        .count();
    let isolated = (4..=8).contains(&digits)
        && parts.chars().all(|c| {
            c.is_ascii_digit() || ('０'..='９').contains(&c) || c.is_whitespace() || c == '-'
        });
    let labeled = digits >= 4
        && (parts.contains("验证码")
            || parts.contains("动态口令")
            || parts.to_ascii_lowercase().contains("verification code")
            || parts.to_ascii_lowercase().contains("one-time password"));
    if isolated || labeled {
        return Err("sensitive");
    }
    Ok(value)
}

fn library_version(db: &Connection) -> Result<i64> {
    db.query_row("SELECT version FROM library_state", [], |r| r.get(0))
        .storage()
}

fn select_record(db: &Connection, id: &str) -> Result<Option<Record>> {
    for (table, local) in [
        ("library_records", false),
        ("library_snippets", false),
        ("library_local_clips", true),
        ("library_word_trials", true),
    ] {
        let record = db
            .query_row(
                &format!("SELECT {FIELDS} FROM {table} r WHERE id=?1"),
                [id],
                Record::read,
            )
            .optional()
            .storage()?;
        if let Some(mut record) = record {
            record.local = local;
            return Ok(Some(record));
        }
    }
    Ok(None)
}

fn current(db: &Connection, request: &Value, now: i64) -> Result<Record> {
    let id = string(request, "id")?;
    if id.len() != 36 {
        return Err("invalid");
    }
    let revision = number(request, "rev")?;
    let record = select_record(db, id)?.ok_or("stale")?;
    if record.expires != 0 && record.expires <= now {
        return Err("expired");
    }
    if record.rev != revision {
        return Err("stale");
    }
    Ok(record)
}

fn word_record(db: &Connection, code: &str, text: &str) -> Result<Option<Record>> {
    db.query_row(
        &format!(
            "SELECT {FIELDS} FROM library_records r WHERE kind='word' AND code=?1 AND text=?2"
        ),
        params![code, text],
        Record::read,
    )
    .optional()
    .storage()
}

fn favorite_id(db: &Connection, id: &str) -> Result<String> {
    db.query_row(
        "SELECT id FROM library_records WHERE kind='favorite' AND origin=?1",
        [id],
        |r| r.get(0),
    )
    .optional()
    .storage()
    .map(Option::unwrap_or_default)
}

fn is_kind(kind: &str) -> bool {
    matches!(kind, "word" | "clip" | "favorite" | "snippet")
}

fn list(db: &Connection, request: &Value, now: i64, version: i64) -> Result<Value> {
    let kind = string(request, "kind")?;
    let filter = request["filter"].as_str().unwrap_or("all");
    let source = match request["source"].as_str() {
        None | Some("all") => "",
        Some("manual") if kind == "word" => " AND learned=0",
        Some("learned") if kind == "word" => " AND learned=1",
        _ => return Err("invalid"),
    };
    let query = request["query"]
        .as_str()
        .unwrap_or("")
        .trim()
        .to_ascii_lowercase();
    let code = query.replace(' ', "");
    let id = request["id"].as_str().unwrap_or("");
    let offset = request["offset"].as_i64().unwrap_or(0);
    let limit = request["limit"].as_i64().unwrap_or(50);
    if !is_kind(kind)
        || !matches!(filter, "all" | "recent" | "pinned")
        || query.len() > 1024
        || (!id.is_empty() && Uuid::parse_str(id).is_err())
        || offset < 0
        || !(1..=MAX_PAGE).contains(&limit)
    {
        return Err("invalid");
    }
    let clip_source = format!(
        "(SELECT {FIELDS},0 AS local FROM library_records r WHERE kind='clip'
          UNION ALL SELECT {FIELDS},1 AS local FROM library_local_clips r)"
    );
    let (table, local) = match kind {
        "snippet" => ("library_snippets", "0"),
        "clip" => (clip_source.as_str(), "r.local"),
        _ => ("library_records", "0"),
    };
    let (count, pins, local_count, local_pins): (i64, i64, i64, i64) = db
        .query_row(
            &format!(
                "SELECT count(*),COALESCE(sum(pinned),0),
                        COALESCE(sum({local}),0),COALESCE(sum(pinned*{local}),0)
                 FROM {table} r WHERE kind=?1 AND (expires=0 OR expires>?2)"
            ),
            params![kind, now],
            |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?)),
        )
        .storage()?;
    let learned: i64 = if kind == "word" {
        db.query_row(
            "SELECT (SELECT count(*) FROM library_records WHERE kind='word' AND learned=1)
                + (SELECT count(*) FROM library_word_trials WHERE expires>?1)",
            [now],
            |r| r.get(0),
        )
        .storage()?
    } else {
        0
    };
    let filter_sql = match filter {
        "pinned" => " AND pinned=1",
        "recent" => " AND used>0",
        _ => "",
    };
    let condition = format!(
        "kind=?1 AND (expires=0 OR expires>?2) AND (?5='' OR id=?5)
          AND (?3='' OR instr(lower(text),?3)>0 OR (?1 IN ('word','snippet') AND instr(code,?4)>0)){filter_sql}{source}"
    );
    let total: i64 = db
        .query_row(
            &format!("SELECT count(*) FROM {table} WHERE {condition}"),
            params![kind, now, query, code, id],
            |r| r.get(0),
        )
        .storage()?;
    let order = if filter == "recent" {
        "used DESC,id"
    } else if kind == "clip" {
        "created DESC,rev DESC,id"
    } else if matches!(kind, "word" | "snippet") && request["modified"] == true {
        "pinned DESC,rev DESC,id"
    } else {
        "pinned DESC,created DESC,id"
    };
    let sql = format!(
        "SELECT {PREVIEW_FIELDS},{FAVORITE},{local} FROM {table} r
                       WHERE {condition} ORDER BY {order} LIMIT ?6 OFFSET ?7"
    );
    let mut statement = db.prepare_cached(&sql).storage()?;
    let rows = statement
        .query_map(params![kind, now, query, code, id, limit, offset], |r| {
            let mut record = Record::read(r)?;
            record.local = r.get(15)?;
            Ok(record.json(r.get(14)?))
        })
        .storage()?
        .collect::<rusqlite::Result<Vec<_>>>()
        .storage()?;
    Ok(json!({
        "rows":rows, "total":total, "count":count, "pins":pins, "learned":learned,
        "localCount":local_count, "localPins":local_pins, "version":version
    }))
}

fn valid_reading(spelling: &str, text: &str) -> bool {
    spelling.contains(' ')
        && spelling.len() <= 128
        && spelling.split(' ').count() == text.chars().count()
        && spelling
            .split(' ')
            .all(|s| (1..=6).contains(&s.len()) && s.bytes().all(|b| b.is_ascii_lowercase()))
}

// A confirmed word has exactly one reusable record. Allow each syllable
// to be written in full or as an initial, and a prefix on the last one.
fn matches_reading(code: &str, spelling: &str) -> bool {
    if code.len() < 2 || spelling.split(' ').count() > code.len() {
        return false;
    }
    let mut offsets = vec![0];
    let mut syllables = spelling.split(' ').peekable();
    while let Some(syllable) = syllables.next() {
        let mut next = Vec::new();
        for start in offsets {
            let tail = &code[start..];
            if syllables.peek().is_none() {
                if !tail.is_empty() && syllable.starts_with(tail) {
                    return true;
                }
                continue;
            }
            if tail.starts_with(syllable) {
                next.push(start + syllable.len());
            }
            if tail.bytes().next() == syllable.bytes().next() {
                next.push(start + 1);
            }
            if ["zh", "ch", "sh"]
                .iter()
                .any(|onset| syllable.starts_with(onset) && tail.starts_with(onset))
            {
                next.push(start + 2);
            }
        }
        if next.is_empty() {
            return false;
        }
        next.sort_unstable();
        next.dedup();
        offsets = next;
    }
    false
}

fn related_words(db: &Connection, request: &Value, code: &str, now: i64) -> Result<Vec<Value>> {
    let Some(readings) = request["readings"].as_object().filter(|m| m.len() <= 40) else {
        return Ok(Vec::new());
    };
    if request["mixed"] != true || code.len() < 2 {
        return Ok(Vec::new());
    }
    let mut result = Vec::new();
    // Indexed probes only for the actual, complete words in this generation.
    let mut by_word=db.prepare_cached(&format!(
        "SELECT {FIELDS} FROM library_records r WHERE kind='word' AND code=?1 AND text=?2 AND learned=1"
    )).storage()?;
    for (word, reading) in readings {
        let Some(spelling) = reading.as_str() else {
            continue;
        };
        if !valid_reading(spelling, word) {
            continue;
        }
        let canonical = spelling.replace(' ', "");
        if code == canonical || !matches_reading(code, spelling) {
            continue;
        }
        let Some(record) = by_word
            .query_row(params![canonical, word], Record::read)
            .optional()
            .storage()?
        else {
            continue;
        };
        let score = record.exact_confirmations(now);
        if score > 0 {
            let mut row = record.json(String::new());
            row["strength"] = json!(score);
            result.push(row);
        }
    }
    // An initials query may not contain a learned combination in the decoder's
    // top 40 at all. Read only a bounded slice of the existing recency index.
    let mut recent=db.prepare_cached(&format!(
        "SELECT {FIELDS} FROM library_records r WHERE kind='word' AND used>0 ORDER BY used DESC,id LIMIT 64"
    )).storage()?;
    let mut records = recent.query([]).storage()?;
    while let Some(row) = records.next().storage()? {
        let record = Record::read(row).storage()?;
        if !record.learned
            || record.code == code
            || readings.contains_key(&record.text)
            || !valid_reading(&record.spelling, &record.text)
            || record.code != record.spelling.replace(' ', "")
        {
            continue;
        }
        let score = record.exact_confirmations(now);
        if score < CONFIRMATION_THRESHOLD || !matches_reading(code, &record.spelling) {
            continue;
        }
        let mut related = record.json(String::new());
        related["strength"] = json!(score);
        related["recalled"] = json!(true);
        result.push(related);
        if result.len() >= 40 {
            break;
        }
    }
    Ok(result)
}

fn lookup(db: &Connection, request: &Value, now: i64, version: i64) -> Result<Value> {
    let (code, _) = pinyin(string(request, "code")?)?;
    let sql = format!(
        "SELECT {FIELDS},CASE WHEN learned=1 THEN
            max(0,min(confirmations,{CONFIRMATION_LIMIT})-max(0,?2-confirmed)/{CONFIRMATION_DECAY_MS})
            ELSE 0 END AS score FROM library_records r
         WHERE kind='word' AND code=?1 ORDER BY pinned DESC,learned,
             CASE WHEN score>={CONFIRMATION_THRESHOLD} THEN score ELSE 0 END DESC,
             CASE WHEN score>={CONFIRMATION_THRESHOLD} THEN confirmed ELSE 0 END DESC,
             CASE WHEN score<{CONFIRMATION_THRESHOLD} THEN used ELSE 0 END DESC,
             created DESC,id LIMIT 40"
    );
    let mut statement = db.prepare_cached(&sql).storage()?;
    let mut scores = serde_json::Map::new();
    let singles = request["singles"].as_object().filter(|m| m.len() <= 40);
    let mut rows = statement
        .query_map(params![code, now], |r| {
            let mut row = Record::read(r)?.json(String::new());
            let score: i64 = r.get(14)?;
            if let Some(text) = row["text"].as_str() {
                if score > 0 && singles.is_some_and(|m| m.contains_key(text)) {
                    scores.insert(text.to_owned(), json!(score));
                }
            }
            row["strength"] = json!(score);
            row["recalled"] = json!(
                score >= CONFIRMATION_THRESHOLD
                    && valid_reading(
                        row["spelling"].as_str().unwrap_or_default(),
                        row["text"].as_str().unwrap_or_default()
                    )
            );
            row["learning_priority"] = json!(if score >= CONFIRMATION_THRESHOLD {
                score
            } else {
                0
            });
            Ok(row)
        })
        .storage()?
        .collect::<rusqlite::Result<Vec<_>>>()
        .storage()?;
    let sql = format!(
        "SELECT {FIELDS} FROM library_snippets r WHERE code=?1 ORDER BY created DESC,id LIMIT 40"
    );
    let mut snippets = db.prepare_cached(&sql).storage()?;
    let mut matching = snippets
        .query_map([&code], |r| {
            let mut row = Record::read(r)?.json(String::new());
            row["learning_priority"] = json!(0);
            Ok(row)
        })
        .storage()?
        .collect::<rusqlite::Result<Vec<_>>>()
        .storage()?;
    matching.append(&mut rows);
    matching.truncate(40);
    // Resolve the current initial's actual dictionary readings by indexed
    // (code,text) pairs in this same read transaction. Never copy a preference
    // to another record: deleting, undoing or aging the full spelling suffices.
    if let Some(singles) = singles.filter(|_| code.len() == 1) {
        let mut query = db
            .prepare_cached(
                "SELECT confirmations,confirmed FROM library_records
                 WHERE kind='word' AND learned=1 AND code=?1 AND text=?2",
            )
            .storage()?;
        for (text, reading) in singles {
            let Some(full) = reading.as_str() else {
                continue;
            };
            if text.chars().count() != 1
                || !(2..=6).contains(&full.len())
                || !full.starts_with(&code)
                || !full.bytes().all(|b| b.is_ascii_lowercase())
            {
                continue;
            }
            let Some((count, at)) = query
                .query_row(params![full, text], |r| {
                    Ok((r.get::<_, i64>(0)?, r.get::<_, i64>(1)?))
                })
                .optional()
                .storage()?
            else {
                continue;
            };
            let elapsed = now.saturating_sub(at).max(0) / CONFIRMATION_DECAY_MS;
            let bonus =
                ((count.clamp(0, CONFIRMATION_LIMIT) - elapsed) / 2).min(CONFIRMATION_THRESHOLD);
            if bonus > 0 {
                let direct = scores.get(text).and_then(Value::as_i64).unwrap_or(0);
                if direct < CONFIRMATION_THRESHOLD {
                    scores.insert(
                        text.clone(),
                        json!((direct + bonus).min(CONFIRMATION_THRESHOLD)),
                    );
                }
            }
        }
    }
    let related = related_words(db, request, &code, now)?;
    let mut result =
        json!({"rows":matching,"version":version,"single_scores":scores,"related":related});
    if request["trials"] == true && code.len() >= 2 {
        let mut statement = db.prepare_cached(&format!(
            "SELECT {FIELDS} FROM library_word_trials r
             WHERE r.code=?1 AND r.created<=?2 AND r.expires>?2 AND NOT EXISTS
             (SELECT 1 FROM library_records w WHERE w.kind='word' AND w.code=r.code AND w.text=r.text)
             ORDER BY r.confirmations DESC,r.used DESC,r.id LIMIT 2"
        )).storage()?;
        let trials = statement
            .query_map(params![code, now], |row| {
                let mut trial = Record::read(row)?;
                trial.local = true;
                Ok(trial.json(String::new()))
            })
            .storage()?
            .collect::<rusqlite::Result<Vec<_>>>()
            .storage()?;
        if !trials.is_empty() {
            result["trials"] = Value::Array(trials);
        }
    }
    Ok(result)
}

struct Change {
    id: String,
    undo: Option<(Vec<Record>, Option<String>)>,
    duplicate: bool,
    local_only: bool,
}

impl Change {
    fn done(id: String) -> Self {
        Self {
            id,
            undo: None,
            duplicate: false,
            local_only: false,
        }
    }

    fn undoable(id: String, before: Vec<Record>, inserted: Option<String>) -> Self {
        Self {
            id,
            undo: Some((before, inserted)),
            duplicate: false,
            local_only: false,
        }
    }

    fn local(id: String) -> Self {
        Self {
            local_only: true,
            ..Self::done(id)
        }
    }

    fn duplicate(id: String) -> Self {
        Self {
            id,
            undo: None,
            duplicate: true,
            local_only: false,
        }
    }
}

fn word_capacity(db: &Connection) -> Result<()> {
    let count: i64 = db
        .query_row(
            "SELECT count(*) FROM library_records WHERE kind='word'",
            [],
            |r| r.get(0),
        )
        .storage()?;
    if count >= MAX_WORDS {
        return Err("storage");
    }
    Ok(())
}

fn add(db: &Connection, request: &Value, now: i64, rev: i64) -> Result<Change> {
    let kind = string(request, "kind")?;
    let text = string(request, "text")?;
    let record = match kind {
        "word" => {
            let text = word(text)?;
            let (code, spelling) = pinyin(string(request, "code")?)?;
            if let Some(duplicate) = word_record(db, &code, text)? {
                return Ok(Change::duplicate(duplicate.id));
            }
            word_capacity(db)?;
            let mut record = Record::new(kind, text, rev, now);
            record.code = code;
            record.spelling = spelling;
            record
        }
        "clip" => Record::new(kind, clip_text(text)?, rev, now),
        "snippet" => {
            let mut record = Record::new(kind, clip_text(text)?, rev, now);
            record.code = zapime_data::windows::shortcut_code(string(request, "code")?)
                .map_err(|_| "invalid")?;
            record.spelling = record.code.clone();
            record
        }
        _ => return Err("invalid"),
    };
    record.write(db)?;
    Ok(Change::done(record.id))
}

fn history_add(db: &Connection, request: &Value, now: i64, rev: i64) -> Result<Change> {
    let text = clip_text(string(request, "text")?)?;
    let latest = db
        .query_row(
            "SELECT id,text FROM library_local_history WHERE expires>?1 ORDER BY rowid DESC LIMIT 1",
            [now],
            |row| Ok((row.get::<_, String>(0)?, row.get::<_, String>(1)?)),
        )
        .optional()
        .storage()?;
    if let Some((id, stored)) = latest {
        if stored == text {
            return Ok(Change::duplicate(id));
        }
    }
    let mut record = Record::new("clip", text, rev, now);
    record.local = true;
    record.write(db)?;
    Ok(Change::local(record.id))
}

fn cloud_copy(db: &Connection, request: &Value, now: i64, rev: i64) -> Result<Change> {
    let source = current(db, request, now)?;
    if !source.local {
        return Err("invalid");
    }
    let existing = db
        .query_row(
            "SELECT id FROM library_records WHERE kind='clip' AND origin=?1 AND expires>?2 AND text=?3",
            params![source.id, now, source.text],
            |row| row.get(0),
        )
        .optional()
        .storage()?;
    if let Some(id) = existing {
        return Ok(Change::duplicate(id));
    }
    let mut copy = Record::new("clip", &source.text, rev, now);
    copy.origin = source.id;
    copy.expires = source.expires;
    copy.write(db)?;
    Ok(Change::done(copy.id))
}

fn set_pin(db: &Connection, record: &mut Record, pinned: bool, rev: i64) -> Result<Option<Record>> {
    let displaced = if pinned && record.kind == "word" {
        let sql = format!("SELECT {FIELDS} FROM library_records r WHERE kind='word' AND pinned=1 AND code=?1 AND id<>?2");
        let row = db
            .query_row(&sql, params![record.code, record.id], Record::read)
            .optional()
            .storage()?;
        if let Some(other) = &row {
            db.execute(
                "UPDATE library_records SET pinned=0,rev=?1 WHERE id=?2",
                params![rev, other.id],
            )
            .storage()?;
        }
        row
    } else {
        None
    };
    record.pinned = pinned;
    record.rev = rev;
    Ok(displaced)
}

fn edit(db: &Connection, request: &Value, mut record: Record, rev: i64) -> Result<Change> {
    let text = string(request, "text")?;
    if record.kind == "word" {
        if record.learned {
            return Err("invalid");
        }
        let (code, spelling) = pinyin(string(request, "code")?)?;
        let text = word(text)?;
        if let Some(duplicate) = word_record(db, &code, text)?.filter(|r| r.id != record.id) {
            return Ok(Change::duplicate(duplicate.id));
        }
        record.text = text.into();
        record.spelling = spelling;
        if record.pinned && record.code != code {
            // Editing the spelling must not replace another pinned word.
            record.pinned = !db
                .query_row(
                    "SELECT EXISTS(SELECT 1 FROM library_records WHERE kind='word' AND pinned=1 AND code=?1)",
                    [&code],
                    |row| row.get::<_, bool>(0),
                )
                .storage()?;
        }
        record.code = code;
    } else {
        record.text = clip_text(text)?.into();
        if record.kind == "snippet" {
            record.code = zapime_data::windows::shortcut_code(string(request, "code")?)
                .map_err(|_| "invalid")?;
            record.spelling = record.code.clone();
        }
    }
    record.rev = rev;
    record.write(db)?;
    Ok(if record.local {
        Change::local(record.id)
    } else {
        Change::done(record.id)
    })
}

fn learn(db: &Connection, request: &Value, now: i64, rev: i64) -> Result<Change> {
    let text = word(string(request, "text")?)?;
    let (code, spelling) = pinyin(string(request, "code")?)?;
    let whole = request["whole"] == true;
    if whole && !valid_reading(&spelling, text) {
        return Err("invalid");
    }
    let existing = word_record(db, &code, text)?;
    if request["trial"] == true {
        if !whole {
            return Err("invalid");
        }
        if existing.is_none() {
            return confirm_trial(db, request, now, rev, code, spelling, text);
        }
        if request.get("id").is_some() {
            return Err("stale");
        }
    }
    let mut record = if let Some(existing) = existing {
        existing
    } else {
        word_capacity(db)?;
        let mut record = Record::new("word", text, rev, now);
        record.code = code;
        record.spelling = spelling.clone();
        record.learned = true;
        record
    };
    record.used = now;
    if record.learned && whole {
        record.spelling = spelling;
    }
    if record.learned && (whole || request["exact"].as_bool() == Some(true)) {
        record.confirmations = (record.exact_confirmations(now) + 1).min(CONFIRMATION_LIMIT);
        record.confirmed = record.confirmed.max(now);
    }
    record.rev = rev;
    record.write(db)?;
    Ok(Change::done(record.id))
}

// Called inside the normal immediate transaction after a successful TSF edit.
// Keep the first deadline fixed. A direct pick must still name the displayed
// revision, while another explicit piece-by-piece composition starts by code.
fn confirm_trial(
    db: &Connection,
    request: &Value,
    now: i64,
    rev: i64,
    code: String,
    spelling: String,
    text: &str,
) -> Result<Change> {
    let mut record = if request.get("id").is_some() {
        let prior = current(db, request, now)?;
        if !prior.local
            || prior.kind != "word"
            || prior.code != code
            || prior.text != text
            || prior.spelling != spelling
            || prior.created > now
        {
            return Err("stale");
        }
        prior
    } else {
        let sql = format!("SELECT {FIELDS} FROM library_word_trials r WHERE code=?1 AND text=?2");
        if let Some(prior) = db
            .query_row(&sql, params![code, text], Record::read)
            .optional()
            .storage()?
        {
            if prior.spelling != spelling || prior.created > now {
                return Err("stale");
            }
            prior
        } else {
            let count: i64 = db
                .query_row("SELECT count(*) FROM library_word_trials", [], |r| r.get(0))
                .storage()?;
            if count >= MAX_WORDS {
                return Err("storage");
            }
            let mut new = Record::new("word", text, rev, now);
            new.code = code;
            new.spelling = spelling;
            new.learned = true;
            new.expires = now.checked_add(TRIAL_MS).ok_or("invalid")?;
            new
        }
    };
    record.rev = rev;
    record.confirmations += 1;
    record.confirmed = now;
    record.used = now;
    record.local = record.confirmations < CONFIRMATION_THRESHOLD;
    if !record.local {
        word_capacity(db)?;
        record.expires = 0;
    }
    record.write(db)?;
    Ok(if record.local {
        Change::local(record.id)
    } else {
        Change::done(record.id)
    })
}

fn pin_candidate(db: &Connection, request: &Value, now: i64, rev: i64) -> Result<Change> {
    let text = word(string(request, "text")?)?;
    let (code, spelling) = pinyin(string(request, "code")?)?;
    let pinned = request["pinned"].as_bool().ok_or("invalid")?;
    let existing = word_record(db, &code, text)?;
    let mut before = Vec::with_capacity(2);
    if request.get("id").is_some() {
        let trial = current(db, request, now)?;
        if existing.is_some()
            || !trial.local
            || trial.kind != "word"
            || trial.code != code
            || trial.text != text
            || trial.created > now
        {
            return Err("stale");
        }
        before.push(trial);
    }
    let (mut record, inserted) = if let Some(record) = existing {
        before.push(record.clone());
        (record, None)
    } else {
        if !pinned {
            return Err("stale");
        }
        word_capacity(db)?;
        let mut record = Record::new("word", text, rev, now);
        record.code = code;
        record.spelling = spelling;
        let id = record.id.clone();
        (record, Some(id))
    };
    if let Some(displaced) = set_pin(db, &mut record, pinned, rev)? {
        before.push(displaced);
    }
    record.write(db)?;
    Ok(Change::undoable(record.id, before, inserted))
}

fn clear(db: &Connection, request: &Value) -> Result<Change> {
    match string(request, "kind")? {
        "word" => {
            let sql = format!(
                "SELECT {FIELDS} FROM library_records r WHERE kind='word' AND learned=1 LIMIT ?1"
            );
            let mut statement = db.prepare_cached(&sql).storage()?;
            let mut before = statement
                .query_map([MAX_WORDS + 1], Record::read)
                .storage()?
                .collect::<rusqlite::Result<Vec<_>>>()
                .storage()?;
            if before.len() as i64 > MAX_WORDS {
                return Err("storage");
            }
            let mut trials = db
                .prepare(&format!("SELECT {FIELDS} FROM library_word_trials r"))
                .storage()?;
            for item in trials.query_map([], Record::read).storage()? {
                let mut trial = item.storage()?;
                trial.local = true;
                before.push(trial);
            }
            db.execute("DELETE FROM library_word_trials", [])
                .storage()?;
            db.execute(
                "DELETE FROM library_records WHERE kind='word' AND learned=1",
                [],
            )
            .storage()?;
            Ok(Change::undoable(String::new(), before, None))
        }
        "clip" => {
            db.execute("DELETE FROM library_records WHERE kind='clip'", [])
                .storage()?;
            Ok(Change::done(String::new()))
        }
        _ => Err("invalid"),
    }
}

fn record_change(db: &Connection, request: &Value, op: &str, now: i64, rev: i64) -> Result<Change> {
    let mut record = current(db, request, now)?;
    if record.local && record.kind == "word" {
        if op != "delete" {
            return Err("invalid");
        }
        db.execute("DELETE FROM library_word_trials WHERE id=?1", [&record.id])
            .storage()?;
        return Ok(Change::undoable(record.id.clone(), vec![record], None));
    }
    match op {
        "edit" => edit(db, request, record, rev),
        "pin" => {
            if matches!(record.kind.as_str(), "favorite" | "snippet") {
                return Err("invalid");
            }
            let mut before = vec![record.clone()];
            let pinned = request["pinned"].as_bool().ok_or("invalid")?;
            if let Some(other) = set_pin(db, &mut record, pinned, rev)? {
                before.push(other);
            }
            record.write(db)?;
            if record.local {
                Ok(Change::local(record.id))
            } else if record.kind == "word" {
                Ok(Change::undoable(record.id, before, None))
            } else {
                Ok(Change::done(record.id))
            }
        }
        "delete" => {
            let table = if record.local {
                "library_local_history"
            } else if record.kind == "snippet" {
                "library_snippets"
            } else {
                "library_records"
            };
            db.execute(&format!("DELETE FROM {table} WHERE id=?1"), [&record.id])
                .storage()?;
            if record.local {
                Ok(Change::local(record.id))
            } else if record.kind == "word" {
                Ok(Change::undoable(record.id.clone(), vec![record], None))
            } else {
                Ok(Change::done(record.id))
            }
        }
        "favorite" => {
            if record.kind != "clip" {
                return Err("invalid");
            }
            let id = favorite_id(db, &record.id)?;
            if !id.is_empty() {
                return Ok(Change::duplicate(id));
            }
            let mut copy = Record::new("favorite", &record.text, rev, now);
            copy.origin = record.id;
            copy.write(db)?;
            Ok(Change::done(copy.id))
        }
        _ => Err("invalid"),
    }
}

impl Library {
    fn open(path: &Path) -> Result<Self> {
        let mut db =
            zapime_data::windows::open_library(path, DATABASE_WAIT).map_err(|_| "storage")?;
        let ready: bool = db
            .query_row(
                "SELECT EXISTS(SELECT 1 FROM sqlite_schema WHERE type='view' AND name='library_local_clips')
                    AND EXISTS(SELECT 1 FROM sqlite_schema WHERE type='table' AND name='library_word_trials')",
                [],
                |row| row.get(0),
            )
            .storage()?;
        if !ready {
            let tx = db
                .transaction_with_behavior(TransactionBehavior::Immediate)
                .storage()?;
            tx.execute_batch(LOCAL_SCHEMA).storage()?;
            tx.commit().storage()?;
        }
        Ok(Self {
            path: path.into(),
            db,
        })
    }

    fn run(&mut self, request: &Value, now: i64) -> Result<Value> {
        // Drop forgotten undo data when the process next handles a library
        // request. Only the most recent undoable change occupies this slot.
        if let Ok(mut slot) = UNDO.try_lock() {
            if slot
                .as_ref()
                .is_some_and(|entry| entry.created.elapsed() > Duration::from_secs(60))
            {
                *slot = None;
            }
        }
        let op = string(request, "op")?;
        if op == "list" && request["kind"] == "clip" {
            // The background listener can be committing this exact copy.
            // Only list workers wait for the writer. Restore the normal
            // budget even when the read fails; never replay a write.
            self.db.busy_timeout(Duration::from_millis(400)).storage()?;
            let result = self.read(request, op, now);
            self.db.busy_timeout(DATABASE_WAIT).storage()?;
            return result;
        }
        if matches!(op, "list" | "get" | "lookup") {
            return self.read(request, op, now);
        }
        self.write(request, op, now)
    }

    fn read(&mut self, request: &Value, op: &str, now: i64) -> Result<Value> {
        let tx = self.db.transaction().storage()?;
        let version = library_version(&tx)?;
        let result = match op {
            "list" => list(&tx, request, now, version),
            "lookup" => lookup(&tx, request, now, version),
            _ => {
                let row = current(&tx, request, now)?;
                Ok(json!({"row":row.json(favorite_id(&tx, &row.id)?)}))
            }
        }?;
        tx.commit().storage()?;
        Ok(result)
    }

    fn write(&mut self, request: &Value, op: &str, now: i64) -> Result<Value> {
        let tx = self
            .db
            .transaction_with_behavior(TransactionBehavior::Immediate)
            .storage()?;
        let version = library_version(&tx)?;
        let rev = version.checked_add(1).ok_or("storage")?;
        tx.execute("DELETE FROM library_word_trials WHERE expires<=?1", [now])
            .storage()?;
        if matches!(op, "clear" | "history_clear" | "candidate")
            && number(request, "version")? != version
        {
            return Err("stale");
        }
        if op == "undo" {
            let token = string(request, "token")?;
            let mut slot = UNDO.lock().map_err(|_| "storage")?;
            let prior = slot
                .as_ref()
                .filter(|prior| {
                    prior.token == token
                        && prior.path == self.path
                        && prior.version == version
                        && prior.created.elapsed() <= Duration::from_secs(60)
                })
                .ok_or("stale")?;
            if let Some(id) = &prior.inserted {
                tx.execute("DELETE FROM library_records WHERE id=?1", [id])
                    .storage()?;
            }
            // Unset the edited rules first so restoring the prior first candidate
            // does not trip the unique index while the current first row exists.
            for old in &prior.before {
                tx.execute("UPDATE library_records SET pinned=0 WHERE id=?1", [&old.id])
                    .storage()?;
            }
            for old in &prior.before {
                let mut old = old.clone();
                if old.local && old.kind == "word" && old.expires <= now {
                    continue;
                }
                old.rev = rev;
                old.write(&tx)?;
            }
            set_version(&tx, rev)?;
            tx.commit().storage()?;
            *slot = None;
            return Ok(json!({"id":"","token":""}));
        }
        let change = match op {
            "add" => add(&tx, request, now, rev),
            "learn" => learn(&tx, request, now, rev),
            "candidate" => pin_candidate(&tx, request, now, rev),
            "clear" => clear(&tx, request),
            "history_add" => history_add(&tx, request, now, rev),
            "history_clear" => {
                tx.execute("DELETE FROM library_local_history", [])
                    .storage()?;
                Ok(Change::local(String::new()))
            }
            "cloud_copy" => cloud_copy(&tx, request, now, rev),
            _ => record_change(&tx, request, op, now, rev),
        }?;
        if change.duplicate {
            return if matches!(op, "history_add" | "cloud_copy") {
                Ok(json!({"id":change.id,"token":"","duplicate":true}))
            } else {
                Ok(json!({"error":"duplicate","id":change.id}))
            };
        }
        if op != "learn" && op != "candidate" {
            tx.execute("DELETE FROM library_local_history WHERE expires<=?1", [now])
                .storage()?;
            if !change.local_only {
                tx.execute(
                    "DELETE FROM library_records WHERE expires>0 AND expires<=?1",
                    [now],
                )
                .storage()?;
            }
        }
        set_version(&tx, rev)?;
        let token = if let Some((before, inserted)) = change.undo {
            let token = Uuid::new_v4().to_string();
            let mut slot = UNDO.lock().map_err(|_| "storage")?;
            tx.commit().storage()?;
            *slot = Some(Undo {
                path: self.path.clone(),
                token: token.clone(),
                version: rev,
                before,
                inserted,
                created: Instant::now(),
            });
            token
        } else {
            tx.commit().storage()?;
            String::new()
        };
        Ok(json!({"id":change.id,"token":token}))
    }
}

#[cfg(test)]
fn learning_column_count(db: &Connection) -> Result<i64> {
    db.query_row(
        "SELECT count(*) FROM pragma_table_info('library_records')
         WHERE name IN ('confirmations','confirmed')",
        [],
        |r| r.get(0),
    )
    .storage()
}

fn set_version(db: &Connection, version: i64) -> Result<()> {
    db.execute("UPDATE library_state SET version=?1", [version])
        .storage()?;
    Ok(())
}

pub(super) fn request(request: &Value) -> Value {
    let result = (|| {
        let path = Path::new(string(request, "db")?);
        if !path.is_absolute() {
            return Err("invalid");
        }
        LIBRARY.with(|storage| {
            let mut storage = storage.try_borrow_mut().map_err(|_| "storage")?;
            if storage.as_ref().is_none_or(|library| library.path != path) {
                *storage = Some(Library::open(path)?);
            }
            storage.as_mut().ok_or("storage")?.run(request, now_ms()?)
        })
    })();
    result.unwrap_or_else(|error| json!({"error":error}))
}

#[cfg(test)]
mod tests {
    use super::*;

    // Serialize scenarios that exercise the process-wide undo slot.
    static CASE: Mutex<()> = Mutex::new(());
    const NOW: i64 = 1_766_000_000_000;

    fn run(lib: &mut Library, request: Value, now: i64) -> Value {
        lib.run(&request, now).unwrap()
    }

    fn first(lib: &mut Library, kind: &str, now: i64) -> Value {
        run(lib, json!({"op":"list","kind":kind}), now)["rows"][0].clone()
    }

    #[test]
    fn snippets_use_existing_library_entry_points() {
        let directory = tempfile::tempdir().unwrap();
        let mut library = Library::open(&directory.path().join("library.sqlite3")).unwrap();
        let created = run(
            &mut library,
            json!({"op":"add","kind":"snippet","code":"Cs","text":"合成短语"}),
            NOW,
        );
        let row = first(&mut library, "snippet", NOW);
        assert_eq!(row["id"], created["id"]);
        assert_eq!(row["code"], "cs");
        assert_eq!(
            run(&mut library, json!({"op":"lookup","code":"cs"}), NOW)["rows"][0]["text"],
            "合成短语"
        );
        run(
            &mut library,
            json!({"op":"edit","id":row["id"],"rev":row["rev"],"code":"wx","text":"更新短语"}),
            NOW + 1,
        );
        assert_eq!(
            run(&mut library, json!({"op":"lookup","code":"cs"}), NOW + 1)["rows"],
            json!([])
        );
        let edited = first(&mut library, "snippet", NOW + 1);
        assert_eq!(edited["code"], "wx");
        assert_eq!(
            run(
                &mut library,
                json!({"op":"get","id":edited["id"],"rev":edited["rev"]}),
                NOW + 1
            )["row"]["text"],
            "更新短语"
        );
        run(
            &mut library,
            json!({"op":"delete","id":edited["id"],"rev":edited["rev"]}),
            NOW + 1,
        );
        assert_eq!(
            run(&mut library, json!({"op":"list","kind":"snippet"}), NOW + 1)["count"],
            0
        );
    }

    #[test]
    fn clipboard_list_during_a_commit_restores_the_normal_busy_timeout() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("concurrent.sqlite3");
        let mut lib = Library::open(&path).unwrap();
        let request = json!({"op":"list","kind":"clip"});
        assert_eq!(run(&mut lib, request.clone(), NOW)["count"], 0);
        let other = Connection::open(&path).unwrap();
        other.execute_batch("BEGIN EXCLUSIVE").unwrap();
        history_add(&other, &json!({"text":"合成剪贴板样例"}), NOW, 1).unwrap();
        let commit = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(320));
            other.execute_batch("COMMIT").unwrap();
        });
        let result = run(&mut lib, request, NOW);
        commit.join().unwrap();
        assert_eq!(result["count"], 1);
        assert_eq!(result["rows"][0]["text"], "合成剪贴板样例");
        let timeout = |lib: &Library| {
            lib.db
                .query_row("PRAGMA busy_timeout", [], |r| r.get::<_, i64>(0))
                .unwrap()
        };
        assert_eq!(timeout(&lib), DATABASE_WAIT.as_millis() as i64);
        assert_eq!(
            lib.run(&json!({"op":"list","kind":"clip","limit":0}), NOW)
                .unwrap_err(),
            "invalid"
        );
        assert_eq!(timeout(&lib), DATABASE_WAIT.as_millis() as i64);
    }

    #[test]
    fn new_combinations_are_local_until_three_confirmations() {
        let _guard = CASE.lock().unwrap();
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("words.sqlite3");
        let mut lib = Library::open(&path).unwrap();
        let begin =
            json!({"op":"learn","trial":true,"whole":true,"text":"重掷","code":"chong zhi"});
        let exact = json!({"op":"lookup","code":"chongzhi","trials":true});
        let short = json!({"op":"lookup","code":"cz","trials":true,"mixed":true,"readings":{}});
        run(&mut lib, begin.clone(), NOW);
        drop(lib);
        let mut lib = Library::open(&path).unwrap();
        let first = run(&mut lib, exact.clone(), NOW + 1);
        let trial = &first["trials"][0];
        assert_eq!(trial["text"], "重掷");
        assert_eq!(trial["expires"], NOW + TRIAL_MS);
        assert_eq!(trial["local"], true);
        assert_eq!(first["rows"], json!([]));
        assert!(
            run(&mut lib, json!({"op":"lookup","code":"chongzhi"}), NOW + 1)
                .get("trials")
                .is_none()
        );
        let abbreviated = run(&mut lib, short.clone(), NOW + 1);
        assert!(abbreviated.get("trials").is_none());
        assert_eq!(abbreviated["related"], json!([]));
        let mut choose = begin;
        choose["id"] = trial["id"].clone();
        choose["rev"] = trial["rev"].clone();
        run(&mut lib, choose.clone(), NOW + 100);
        assert_eq!(lib.run(&choose, NOW + 101).unwrap_err(), "stale");
        let second = run(&mut lib, exact.clone(), NOW + 102);
        assert_eq!(second["trials"][0]["expires"], NOW + TRIAL_MS);
        assert_eq!(second["rows"], json!([]));
        assert_eq!(
            lib.db
                .query_row("SELECT count(*) FROM library_records", [], |r| r
                    .get::<_, i64>(0))
                .unwrap(),
            0
        );
        choose["rev"] = second["trials"][0]["rev"].clone();
        run(&mut lib, choose.clone(), NOW + TRIAL_MS - 1);
        assert_eq!(lib.run(&choose, NOW + TRIAL_MS).unwrap_err(), "stale");
        let third = run(&mut lib, exact, NOW + TRIAL_MS);
        assert!(third.get("trials").is_none());
        assert_eq!(third["rows"][0]["text"], "重掷");
        assert_eq!(third["rows"][0]["strength"], 3);
        assert_eq!(third["rows"][0]["recalled"], true);
        assert_eq!(
            run(&mut lib, short, NOW + TRIAL_MS)["related"][0]["text"],
            "重掷"
        );
    }

    #[test]
    fn trial_deadline_manual_override_delete_and_clear_are_final() {
        let _guard = CASE.lock().unwrap();
        let dir = tempfile::tempdir().unwrap();
        let mut lib = Library::open(&dir.path().join("words.sqlite3")).unwrap();
        let begin =
            json!({"op":"learn","trial":true,"whole":true,"text":"重掷","code":"chong zhi"});
        let exact = json!({"op":"lookup","code":"chongzhi","trials":true});
        run(&mut lib, begin.clone(), NOW);
        run(&mut lib, begin.clone(), NOW + TRIAL_MS - 1);
        let old = run(&mut lib, exact.clone(), NOW + TRIAL_MS - 1)["trials"][0].clone();
        let later = NOW + TRIAL_MS;
        assert!(run(&mut lib, exact.clone(), later).get("trials").is_none());
        assert_eq!(
            lib.run(&json!({"op":"get","id":old["id"],"rev":old["rev"]}), later)
                .unwrap_err(),
            "expired"
        );
        run(&mut lib, begin.clone(), later);
        let new = run(&mut lib, exact.clone(), later);
        let trial = &new["trials"][0];
        assert_ne!(trial["id"], old["id"]);
        let delete = json!({"op":"delete","id":trial["id"],"rev":trial["rev"]});
        let token = run(&mut lib, delete, later);
        assert!(run(&mut lib, exact.clone(), later).get("trials").is_none());
        run(&mut lib, json!({"op":"undo","token":token["token"]}), later);
        let restored = run(&mut lib, exact.clone(), later);
        assert_eq!(restored["trials"][0]["id"], trial["id"]);
        run(
            &mut lib,
            json!({"op":"clear","kind":"word","version":restored["version"]}),
            later,
        );
        assert!(run(&mut lib, exact.clone(), later).get("trials").is_none());
        run(&mut lib, begin.clone(), later);
        let before = run(&mut lib, exact.clone(), later);
        let t = &before["trials"][0];
        let pin = json!({"op":"candidate","id":t["id"],"rev":t["rev"],"version":before["version"],
            "code":"chongzhi","text":"重掷","pinned":true});
        run(&mut lib, pin, later);
        run(&mut lib, begin, later);
        let after = run(&mut lib, exact, later);
        assert_eq!(after["rows"][0]["learned"], false);
        assert_eq!(after["rows"][0]["pinned"], true);
        assert!(after.get("trials").is_none());
    }

    #[test]
    fn initial_uses_only_decayed_confirmed_single_readings() {
        let _guard = CASE.lock().unwrap();
        let directory = tempfile::tempdir().unwrap();
        let mut library = Library::open(&directory.path().join("test.sqlite3")).unwrap();
        let lookup = json!({"op":"lookup","code":"l","singles":{"了":"le","里":"li","来":"lai"}});
        let learn = json!({"op":"learn","code":"le","text":"了","exact":true});
        for n in 1..=8 {
            run(&mut library, learn.clone(), NOW + n);
            run(
                &mut library,
                json!({"op":"learn","code":"li","text":"里","exact":false}),
                NOW + n,
            );
            run(
                &mut library,
                json!({"op":"learn","code":"lai","text":"来信","exact":true}),
                NOW + n,
            );
            let result = run(&mut library, lookup.clone(), NOW + n);
            assert_eq!(result["rows"], json!([]));
            let scores = &result["single_scores"];
            assert_eq!(scores["了"].as_i64().unwrap_or(0), (n / 2).min(3));
            assert!(scores["里"].is_null() && scores["来"].is_null());
        }
        let decay = NOW + 8 + 7 * CONFIRMATION_DECAY_MS;
        assert_eq!(
            run(&mut library, lookup.clone(), decay)["single_scores"],
            json!({})
        );
        for n in 1..=4 {
            run(
                &mut library,
                json!({"op":"learn","code":"l","text":"来","exact":true}),
                decay + n,
            );
            assert_eq!(
                run(&mut library, lookup.clone(), decay + n)["single_scores"]["来"],
                n
            );
        }
    }

    #[test]
    fn confirmed_phrases_transfer_without_copying_or_reviving_rows() {
        let _guard = CASE.lock().unwrap();
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("test.sqlite3");
        let mut library = Library::open(&path).unwrap();
        let choose = json!({"op":"learn","text":"手机版本","code":"shou ji ban ben","whole":true,"exact":false});
        let partial = json!({"op":"lookup","code":"shoujibanb","mixed":true,
            "readings":{"手机版本":"shou ji ban ben"}});
        let initials = json!({"op":"lookup","code":"sjbb","mixed":true,"readings":{}});
        let spelled = json!({"op":"lookup","code":"shoujibanben","mixed":true,"readings":{}});
        for n in 1..=3 {
            run(&mut library, choose.clone(), NOW + n);
            let mixed = run(&mut library, partial.clone(), NOW + n);
            assert_eq!(mixed["related"][0]["strength"], n);
            assert_eq!(mixed["rows"], json!([]));
            let short = run(&mut library, initials.clone(), NOW + n);
            assert_eq!(
                short["related"].as_array().unwrap().len(),
                usize::from(n == 3)
            );
        }
        drop(library);
        let mut library = Library::open(&path).unwrap();
        let full = run(&mut library, spelled.clone(), NOW + 4);
        let short = run(&mut library, initials.clone(), NOW + 4);
        let record = &full["rows"][0];
        assert_eq!(record["strength"], 3);
        assert_eq!(record["id"], short["related"][0]["id"]);
        assert_eq!(short["related"][0]["recalled"], true);
        for code in ["sjbanb", "shoujibb", "shoujibanbe", "shjbb"] {
            let mut request = initials.clone();
            request["code"] = json!(code);
            assert_eq!(
                run(&mut library, request, NOW + 4)["related"][0]["id"],
                record["id"]
            );
        }
        for code in ["s", "sjb", "sjjb", "sjbbb", "shoujibanx"] {
            let mut request = initials.clone();
            request["code"] = json!(code);
            assert_eq!(run(&mut library, request, NOW + 4)["related"], json!([]));
        }
        let mut disabled = partial.clone();
        disabled["mixed"] = json!(false);
        assert_eq!(run(&mut library, disabled, NOW + 4)["related"], json!([]));
        assert_eq!(
            run(
                &mut library,
                initials.clone(),
                NOW + 4 + CONFIRMATION_DECAY_MS
            )["related"],
            json!([])
        );
        assert_eq!(
            library.run(
                &json!({"op":"learn","code":"shou ji","text":"手机版本","whole":true}),
                NOW + 5
            ),
            Err("invalid")
        );
        run(
            &mut library,
            json!({"op":"delete","id":record["id"],"rev":record["rev"]}),
            NOW + 6,
        );
        assert_eq!(run(&mut library, initials, NOW + 7)["related"], json!([]));
        assert_eq!(run(&mut library, partial, NOW + 7)["related"], json!([]));
        assert_eq!(run(&mut library, spelled, NOW + 7)["rows"], json!([]));
    }

    #[test]
    fn exact_learning_is_bounded_decayable_and_undoable() {
        let _guard = CASE.lock().unwrap();
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("test.sqlite3");
        let mut library = Library::open(&path).unwrap();
        let lookup = json!({"op":"lookup","code":"yinxing"});
        let exact = json!({"op":"learn","code":"yinxing","text":"银杏","exact":true});
        let inexact = json!({"op":"learn","code":"yinxing","text":"音形","exact":false});
        let legacy = json!({"op":"learn","code":"yinxing","text":"音形"});
        for n in 1..=CONFIRMATION_THRESHOLD {
            run(&mut library, exact.clone(), NOW + n);
            run(&mut library, inexact.clone(), NOW + n);
            run(&mut library, legacy.clone(), NOW + n);
            let result = run(&mut library, lookup.clone(), NOW + n);
            let rows = result["rows"].as_array().unwrap();
            assert_eq!(
                rows.iter().find(|r| r["text"] == "银杏").unwrap()["learning_priority"],
                if n == CONFIRMATION_THRESHOLD { n } else { 0 }
            );
            assert_eq!(
                rows.iter().find(|r| r["text"] == "音形").unwrap()["learning_priority"],
                0
            );
        }
        for n in 1..=CONFIRMATION_LIMIT {
            run(
                &mut library,
                exact.clone(),
                NOW + CONFIRMATION_THRESHOLD + n,
            );
        }
        drop(library);
        let mut library = Library::open(&path).unwrap();
        let now = NOW + CONFIRMATION_THRESHOLD + CONFIRMATION_LIMIT;
        let result = run(&mut library, lookup.clone(), now);
        assert_eq!(result["rows"][0]["text"], "银杏");
        assert_eq!(result["rows"][0]["learning_priority"], CONFIRMATION_LIMIT);

        let deleted = run(
            &mut library,
            json!({"op":"delete","id":result["rows"][0]["id"],"rev":result["rows"][0]["rev"]}),
            now,
        );
        assert_eq!(
            run(&mut library, lookup.clone(), now)["rows"]
                .as_array()
                .unwrap()
                .len(),
            1
        );
        run(
            &mut library,
            json!({"op":"undo","token":deleted["token"]}),
            now,
        );
        let result = run(&mut library, lookup.clone(), now);
        assert_eq!(result["rows"][0]["learning_priority"], CONFIRMATION_LIMIT);
        let cleared = run(
            &mut library,
            json!({"op":"clear","kind":"word","version":result["version"]}),
            now,
        );
        assert_eq!(run(&mut library, lookup.clone(), now)["rows"], json!([]));
        run(
            &mut library,
            json!({"op":"undo","token":cleared["token"]}),
            now,
        );
        assert_eq!(
            run(&mut library, lookup.clone(), now)["rows"][0]["learning_priority"],
            CONFIRMATION_LIMIT
        );

        let stale = now + CONFIRMATION_LIMIT * CONFIRMATION_DECAY_MS;
        run(&mut library, legacy, stale);
        let result = run(&mut library, lookup.clone(), stale);
        assert!(result["rows"]
            .as_array()
            .unwrap()
            .iter()
            .all(|r| r["learning_priority"] == 0));
        run(&mut library, exact, stale);
        let result = run(&mut library, lookup, stale);
        assert!(result["rows"]
            .as_array()
            .unwrap()
            .iter()
            .all(|r| r["learning_priority"] == 0));
    }

    #[test]
    fn optional_learning_columns_migrate_v1_without_changing_old_writes() {
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("old.sqlite3");
        let id = Uuid::new_v4().to_string();
        {
            let old = Connection::open(&path).unwrap();
            old.execute_batch(SCHEMA).unwrap();
            old.pragma_update(None, "application_id", APPLICATION_ID)
                .unwrap();
            old.pragma_update(None, "user_version", 1).unwrap();
            old.execute(
                "INSERT INTO library_records(id,rev,kind,text,code,spelling,learned,created,used)
                 VALUES (?1,0,'word','银杏','yinxing','yin xing',1,?2,?2)",
                params![id, NOW],
            )
            .unwrap();
            assert_eq!(learning_column_count(&old).unwrap(), 0);
        }
        let mut library = Library::open(&path).unwrap();
        assert_eq!(learning_column_count(&library.db).unwrap(), 2);
        let lookup = json!({"op":"lookup","code":"yinxing"});
        assert_eq!(
            run(&mut library, lookup.clone(), NOW)["rows"][0]["learning_priority"],
            0
        );
        for n in 1..=CONFIRMATION_THRESHOLD {
            run(
                &mut library,
                json!({"op":"learn","code":"yinxing","text":"银杏","exact":true}),
                NOW + n,
            );
        }
        drop(library);
        {
            let old = Connection::open(&path).unwrap();
            let version: i64 = old
                .pragma_query_value(None, "user_version", |r| r.get(0))
                .unwrap();
            assert_eq!(version, 1);
            // An existing older host can update this record without naming the new columns.
            old.execute(
                "UPDATE library_records SET used=?1 WHERE id=?2",
                params![NOW + CONFIRMATION_THRESHOLD + 1, id],
            )
            .unwrap();
        }
        let mut library = Library::open(&path).unwrap();
        assert_eq!(learning_column_count(&library.db).unwrap(), 2);
        let row = &run(&mut library, lookup, NOW + CONFIRMATION_THRESHOLD + 1)["rows"][0];
        assert_eq!(row["id"], id);
        assert_eq!(row["learning_priority"], CONFIRMATION_THRESHOLD);
    }

    #[test]
    fn dictionary_revision_search_learning_pin_and_undo() {
        let _guard = CASE.lock().unwrap();
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("test.sqlite3");
        let mut library = Library::open(&path).unwrap();
        let first_word = run(
            &mut library,
            json!({
                "op":"add","kind":"word","text":"明天","code":"Ming Tian"
            }),
            NOW,
        );
        let duplicate = run(
            &mut library,
            json!({
                "op":"add","kind":"word","text":"明天","code":"mingtian"
            }),
            NOW,
        );
        assert_eq!(
            duplicate,
            json!({"error":"duplicate","id":first_word["id"]})
        );
        run(
            &mut library,
            json!({"op":"learn","code":"mingtian","text":"明天"}),
            NOW + 1,
        );
        run(
            &mut library,
            json!({"op":"learn","code":"mingtian","text":"铭天"}),
            NOW + 2,
        );
        let search = run(
            &mut library,
            json!({
                "op":"list","kind":"word","query":"Ming tian","filter":"recent","limit":1
            }),
            NOW + 2,
        );
        assert_eq!(search["total"], 2);
        assert_eq!(search["learned"], 1);
        assert_eq!(search["rows"][0]["text"], "铭天");
        for (source, expected) in [("manual", "明天"), ("learned", "铭天")] {
            let subset = run(
                &mut library,
                json!({"op":"list","kind":"word","source":source,"query":"ming tian","limit":1}),
                NOW + 2,
            );
            assert_eq!(subset["total"], 1);
            assert_eq!(subset["rows"][0]["text"], expected);
        }
        let mut other = Library::open(&path).unwrap();
        let mut lookup = run(
            &mut library,
            json!({"op":"lookup","code":"mingtian"}),
            NOW + 2,
        );
        let original = lookup["rows"][0].clone();
        assert_eq!(original["text"], "明天");
        assert_eq!(original["spelling"], "ming tian");
        assert_eq!(original["learned"], false);
        assert_eq!(original["used"], NOW + 1);
        let first_pin = run(
            &mut other,
            json!({
                "op":"pin","id":original["id"],"rev":original["rev"],"pinned":true
            }),
            NOW + 3,
        );
        assert_eq!(library.run(&json!({
            "op":"candidate","code":"mingtian","text":"铭天","pinned":true,"version":lookup["version"]
        }), NOW + 3), Err("stale"));
        lookup = run(
            &mut library,
            json!({"op":"lookup","code":"mingtian"}),
            NOW + 3,
        );
        let second_pin = run(
            &mut library,
            json!({
                "op":"candidate","code":"mingtian","text":"铭天","pinned":true,"version":lookup["version"]
            }),
            NOW + 4,
        );
        lookup = run(
            &mut library,
            json!({"op":"lookup","code":"mingtian"}),
            NOW + 4,
        );
        assert_eq!(lookup["rows"][0]["text"], "铭天");
        assert_eq!(lookup["rows"][1]["pinned"], false);
        assert_eq!(
            other.run(&json!({"op":"undo","token":first_pin["token"]}), NOW + 4),
            Err("stale")
        );
        run(
            &mut library,
            json!({"op":"undo","token":second_pin["token"]}),
            NOW + 5,
        );
        lookup = run(
            &mut library,
            json!({"op":"lookup","code":"mingtian"}),
            NOW + 5,
        );
        assert_eq!(lookup["rows"][0]["text"], "明天");
        assert_eq!(lookup["rows"][0]["pinned"], true);
        let clear = run(
            &mut other,
            json!({
                "op":"clear","kind":"word","version":lookup["version"]
            }),
            NOW + 5,
        );
        assert_eq!(
            run(&mut library, json!({"op":"list","kind":"word"}), NOW + 5)["count"],
            1
        );
        run(
            &mut other,
            json!({"op":"undo","token":clear["token"]}),
            NOW + 5,
        );
        let restored = run(
            &mut library,
            json!({"op":"list","kind":"word","query":"铭"}),
            NOW + 5,
        );
        let row = &restored["rows"][0];
        assert!(row["rev"].as_i64().unwrap() > lookup["rows"][1]["rev"].as_i64().unwrap());
        let delta = run(
            &mut library,
            json!({"op":"delete","id":row["id"],"rev":row["rev"]}),
            NOW + 6,
        );
        run(
            &mut other,
            json!({"op":"learn","code":"ceshi","text":"测试"}),
            NOW + 7,
        );
        assert_eq!(
            library.run(&json!({"op":"undo","token":delta["token"]}), NOW + 7),
            Err("stale")
        );
    }

    #[test]
    fn local_clip_history_is_ordered_revisable_and_excluded_from_capture() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("library.sqlite3");
        let mut library = Library::open(&path).unwrap();
        // Model the kind-5 capture boundary at the same table that the W8
        // triggers observe. A local action must emit no clip mutation.
        library
            .db
            .execute_batch(
                "CREATE TEMP TABLE captures(action TEXT);
                 CREATE TEMP TRIGGER captured_insert AFTER INSERT ON library_records
                   WHEN NEW.kind='clip' BEGIN INSERT INTO captures VALUES ('insert'); END;
                 CREATE TEMP TRIGGER captured_update AFTER UPDATE ON library_records
                   WHEN NEW.kind='clip' BEGIN INSERT INTO captures VALUES ('update'); END;
                 CREATE TEMP TRIGGER captured_delete AFTER DELETE ON library_records
                   WHEN OLD.kind='clip' BEGIN INSERT INTO captures VALUES ('delete'); END;",
            )
            .unwrap();

        let legacy = run(
            &mut library,
            json!({"op":"add","kind":"clip","text":"旧版保存的合成资料"}),
            NOW,
        );
        for text in ["　", "123 456", "验证码 １２３４５６", "文\0字"] {
            assert!(library
                .run(&json!({"op":"history_add","text":text}), NOW)
                .is_err());
        }
        assert_eq!(
            library.run(&json!({"op":"history_add","text":"样".repeat(8193)}), NOW),
            Err("invalid")
        );
        let first_text = format!("{}\n搜索合成词", "设计评审。".repeat(22));
        let first_history = run(
            &mut library,
            json!({"op":"history_add","text":first_text}),
            NOW + 1,
        );
        let old = run(&mut library, json!({"op":"list","kind":"clip"}), NOW + 1);
        assert_eq!(old["localCount"], 1);
        assert_eq!(old["rows"][0]["id"], first_history["id"]);
        assert_eq!(old["rows"][0]["local"], true);
        assert_eq!(old["rows"][1]["id"], legacy["id"]);
        assert_eq!(old["rows"][1]["local"], false);
        let repeated = run(
            &mut library,
            json!({"op":"history_add","text":first_text}),
            NOW + 2,
        );
        assert_eq!(repeated["id"], first_history["id"]);
        assert_eq!(repeated["duplicate"], true);
        let unchanged = run(&mut library, json!({"op":"list","kind":"clip"}), NOW + 2);
        assert_eq!(unchanged["version"], old["version"]);
        assert_eq!(unchanged["rows"][0]["expires"], NOW + 1 + TTL_MS);

        let second = run(
            &mut library,
            json!({"op":"history_add","text":"另一条测试资料"}),
            NOW + 3,
        );
        let row = &old["rows"][0];
        let full = run(
            &mut library,
            json!({"op":"get","id":row["id"],"rev":row["rev"]}),
            NOW + 3,
        );
        assert_eq!(full["row"]["text"], first_text);
        assert_eq!(full["row"]["local"], true);
        run(
            &mut library,
            json!({"op":"pin","id":row["id"],"rev":row["rev"],"pinned":true}),
            NOW + 4,
        );
        let pinned = run(
            &mut library,
            json!({"op":"list","kind":"clip","filter":"pinned","query":"搜索合成词"}),
            NOW + 4,
        );
        assert_eq!(pinned["localPins"], 1);
        assert_eq!(pinned["total"], 1);
        assert_eq!(pinned["rows"][0]["expires"], NOW + 1 + TTL_MS);
        let latest = first(&mut library, "clip", NOW + 4);
        assert_eq!(latest["id"], second["id"]);
        let paged = run(
            &mut library,
            json!({"op":"list","kind":"clip","offset":1,"limit":1}),
            NOW + 4,
        );
        assert_eq!(paged["total"], 3);
        assert_eq!(paged["rows"][0]["id"], first_history["id"]);
        assert_eq!(
            library.run(
                &json!({"op":"history_clear","version":old["version"]}),
                NOW + 4
            ),
            Err("stale")
        );
        let pinned = &pinned["rows"][0];
        assert_eq!(
            library.run(
                &json!({"op":"edit","id":row["id"],"rev":row["rev"],"text":"旧版本"}),
                NOW + 4
            ),
            Err("stale")
        );
        run(
            &mut library,
            json!({"op":"edit","id":pinned["id"],"rev":pinned["rev"],"text":"修改后的合成资料"}),
            NOW + 5,
        );

        let copy_source = run(
            &mut library,
            json!({"op":"list","kind":"clip","query":"修改后的合成"}),
            NOW + 5,
        );
        let copy_source_row = &copy_source["rows"][0];
        assert_eq!(copy_source_row["expires"], NOW + 1 + TTL_MS);
        let cloud_request =
            json!({"op":"cloud_copy","id":copy_source_row["id"],"rev":copy_source_row["rev"]});
        let cloud = run(&mut library, cloud_request.clone(), NOW + 6);
        let duplicate = run(&mut library, cloud_request, NOW + 7);
        assert_eq!(duplicate["id"], cloud["id"]);
        assert_eq!(duplicate["duplicate"], true);
        let cloud_row = first(&mut library, "clip", NOW + 7);
        assert_eq!(cloud_row["id"], cloud["id"]);
        assert_eq!(cloud_row["local"], false);
        assert_eq!(cloud_row["expires"], NOW + 1 + TTL_MS);
        assert_eq!(
            library.run(
                &json!({"op":"cloud_copy","id":cloud_row["id"],"rev":cloud_row["rev"]}),
                NOW + 7
            ),
            Err("invalid")
        );
        let favorite = run(
            &mut library,
            json!({"op":"favorite","id":copy_source_row["id"],"rev":copy_source_row["rev"]}),
            NOW + 8,
        );
        let before_deletion = run(&mut library, json!({"op":"list","kind":"clip"}), NOW + 8);
        let second_row = before_deletion["rows"]
            .as_array()
            .unwrap()
            .iter()
            .find(|row| row["id"] == second["id"])
            .unwrap();
        run(
            &mut library,
            json!({"op":"delete","id":second_row["id"],"rev":second_row["rev"]}),
            NOW + 8,
        );
        let before_clear = run(&mut library, json!({"op":"list","kind":"clip"}), NOW + 9);
        assert_eq!(before_clear["localCount"], 1);
        run(
            &mut library,
            json!({"op":"history_clear","version":before_clear["version"]}),
            NOW + 9,
        );
        let left = run(&mut library, json!({"op":"list","kind":"clip"}), NOW + 9);
        assert_eq!(left["localCount"], 0);
        assert_eq!(left["total"], 2);
        assert_eq!(
            first(&mut library, "favorite", NOW + 9)["id"],
            favorite["id"]
        );
        assert_eq!(
            library
                .db
                .query_row("SELECT group_concat(action) FROM captures", [], |row| {
                    row.get::<_, String>(0)
                })
                .unwrap(),
            "insert,insert"
        );
    }

    #[test]
    fn local_clip_history_expires_without_reusing_the_old_record() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("library.sqlite3");
        let mut library = Library::open(&path).unwrap();
        let recording = json!({"op":"history_add","text":"临时剪贴板合成样本"});
        let created = run(&mut library, recording.clone(), NOW);
        let row = first(&mut library, "clip", NOW);
        let favorite = run(
            &mut library,
            json!({"op":"favorite","id":row["id"],"rev":row["rev"]}),
            NOW + 1,
        );
        drop(library);
        let mut library = Library::open(&path).unwrap();
        let expiry = NOW + TTL_MS;
        assert_eq!(
            library.run(&json!({"op":"get","id":row["id"],"rev":row["rev"]}), expiry),
            Err("expired")
        );
        assert_eq!(
            library.run(
                &json!({"op":"cloud_copy","id":row["id"],"rev":row["rev"]}),
                expiry
            ),
            Err("expired")
        );
        let fresh = run(&mut library, recording, expiry);
        assert_ne!(fresh["id"], created["id"]);
        assert_eq!(
            first(&mut library, "clip", expiry)["expires"],
            expiry + TTL_MS
        );
        assert_eq!(
            first(&mut library, "favorite", expiry)["id"],
            favorite["id"]
        );
        let physical_count: i64 = library
            .db
            .query_row("SELECT count(*) FROM library_local_history", [], |row| {
                row.get(0)
            })
            .unwrap();
        assert_eq!(physical_count, 1);
    }

    #[test]
    fn clipboard_expiry_and_independent_favorite() {
        let _guard = CASE.lock().unwrap();
        let directory = tempfile::tempdir().unwrap();
        let mut library = Library::open(&directory.path().join("test.sqlite3")).unwrap();
        for text in ["　", "123 456", "验证码 １２３４５６", "文\0字"] {
            assert!(library
                .run(&json!({"op":"add","kind":"clip","text":text}), NOW)
                .is_err());
        }
        let message = "周五下午开会。".repeat(30);
        run(
            &mut library,
            json!({"op":"add","kind":"clip","text":message}),
            NOW,
        );
        let clip = first(&mut library, "clip", NOW);
        assert_eq!(clip["text"].as_str().unwrap().chars().count(), 100);
        assert_eq!(
            run(
                &mut library,
                json!({
                    "op":"get","id":clip["id"],"rev":clip["rev"]
                }),
                NOW
            )["row"]["text"],
            message
        );
        let favorite = run(
            &mut library,
            json!({"op":"favorite","id":clip["id"],"rev":clip["rev"]}),
            NOW,
        );
        let linked = first(&mut library, "clip", NOW);
        assert_eq!(linked["favorite"], favorite["id"]);
        run(
            &mut library,
            json!({
                "op":"pin","id":linked["id"],"rev":linked["rev"],"pinned":true
            }),
            NOW + 1,
        );
        let pinned = first(&mut library, "clip", NOW + 1);
        assert_eq!(pinned["expires"], NOW + TTL_MS);
        assert_eq!(
            library.run(
                &json!({"op":"get","id":clip["id"],"rev":clip["rev"]}),
                NOW + 1
            ),
            Err("stale")
        );
        run(
            &mut library,
            json!({
                "op":"edit","id":pinned["id"],"rev":pinned["rev"],"text":"改到周六"
            }),
            NOW + 2,
        );
        let edited = first(&mut library, "clip", NOW + 2);
        assert_eq!(edited["expires"], NOW + TTL_MS);
        let expiry = NOW + TTL_MS;
        let list = run(
            &mut library,
            json!({"op":"list","kind":"clip","filter":"pinned"}),
            expiry,
        );
        assert_eq!(list["total"], 0);
        assert_eq!(list["count"], 0);
        assert_eq!(
            library.run(
                &json!({
                    "op":"get","id":edited["id"],"rev":edited["rev"]
                }),
                expiry
            ),
            Err("expired")
        );
        let saved = run(
            &mut library,
            json!({"op":"list","kind":"favorite","id":favorite["id"]}),
            expiry,
        );
        assert_eq!(saved["rows"][0]["expires"], 0);
        let saved = &saved["rows"][0];
        assert_eq!(
            run(
                &mut library,
                json!({
                    "op":"get","id":saved["id"],"rev":saved["rev"]
                }),
                expiry
            )["row"]["text"],
            message
        );
        run(
            &mut library,
            json!({"op":"add","kind":"clip","text":"另一个临时样例"}),
            expiry,
        );
        assert_eq!(
            library.run(
                &json!({"op":"clear","kind":"clip","version":list["version"]}),
                expiry
            ),
            Err("stale")
        );
        let latest = run(&mut library, json!({"op":"list","kind":"clip"}), expiry);
        assert_eq!(
            run(
                &mut library,
                json!({
                    "op":"clear","kind":"clip","version":latest["version"]
                }),
                expiry
            )["token"],
            ""
        );
        assert_eq!(
            run(&mut library, json!({"op":"list","kind":"favorite"}), expiry)["count"],
            1
        );
        let physical_clips: i64 = library
            .db
            .query_row(
                "SELECT count(*) FROM library_records WHERE kind='clip'",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(physical_clips, 0);
    }
}
