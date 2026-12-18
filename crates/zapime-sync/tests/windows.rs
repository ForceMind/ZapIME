// SPDX-License-Identifier: GPL-3.0-only
use rusqlite::{params, Connection};
use serde_json::{json, Value};
use std::{path::Path, time::Duration};
use uuid::Uuid;
use zapime_data::sync::UploadOperation;
use zapime_sync::{windows, workspace::Material, Change};

fn fixture() -> tempfile::TempDir {
    // macOS TMPDIR can traverse /var -> /private/var. Resolve the temporary
    // parent only, preserving SQLite NOFOLLOW for every database open.
    let parent = std::env::temp_dir();
    #[cfg(unix)]
    let parent = parent.canonicalize().unwrap();
    tempfile::tempdir_in(parent).unwrap()
}

fn call(root: &Path, key: &Material, request: Value, body: &[u8]) -> Value {
    windows::handle(root, key.profile, key, &request, body).unwrap()
}
fn database(root: &Path) -> Connection {
    zapime_data::windows::open_library(&root.join("library.sqlite3"), Duration::from_millis(200))
        .unwrap()
}
fn bind(root: &Path, key: &Material) {
    assert_eq!(call(root, key, json!({"op":"bind"}), b"")["bound"], true);
}
fn stage(root: &Path, key: &Material, kind: u8, device: Uuid) -> Value {
    call(
        root,
        key,
        json!({"op":"stage","kind":kind,"device_id":device}),
        b"",
    )
}
fn change(stage: &Value, account: Uuid, device: Uuid, revision: u64) -> Change {
    Change {
        account_id: account,
        device_id: device,
        revision,
        operation: serde_json::from_str::<UploadOperation>(stage["wire"].as_str().unwrap())
            .unwrap(),
    }
}
fn ack(root: &Path, key: &Material, change: &Change) -> Value {
    call(
        root,
        key,
        json!({"op":"ack","kind":change.operation.kind,"device_id":change.device_id,"operation_id":change.operation.operation_id}),
        &serde_json::to_vec(change).unwrap(),
    )
}
fn page(kind: u8, after: u64, changes: &[Change]) -> Vec<u8> {
    let next = after + changes.len() as u64;
    serde_json::to_vec(
        &json!({"kind":kind,"after":after,"next_cursor":next,"head":next,"changes":changes}),
    )
    .unwrap()
}
fn pull(root: &Path, key: &Material, kind: u8, after: u64, changes: &[Change]) -> Value {
    call(
        root,
        key,
        json!({"op":"pull","kind":kind,"after":after}),
        &page(kind, after, changes),
    )
}
fn status(root: &Path, key: &Material, kind: u8) -> Value {
    let value = call(root, key, json!({"op":"status"}), b"");
    value["kinds"]
        .as_array()
        .unwrap()
        .iter()
        .find(|r| r["kind"] == kind)
        .unwrap()
        .clone()
}
fn word(db: &Connection, id: Uuid, code: &str, text: &str, learned: bool) {
    let revision = zapime_data::windows::next_revision(db).unwrap();
    db.execute("INSERT INTO library_records(id,rev,kind,text,code,spelling,learned,created,confirmations,confirmed)
        VALUES (?1,?2,'word',?3,?4,?4,?5,1,?6,1)",params![id.to_string(),revision,text,code,learned,if learned {5} else {0}]).unwrap();
}
fn snippet(db: &Connection, id: Uuid, code: &str, text: &str) {
    let revision = zapime_data::windows::next_revision(db).unwrap();
    db.execute(
        "INSERT INTO library_snippets(id,rev,text,code,spelling,created) VALUES (?1,?2,?3,?4,?4,1)",
        params![id.to_string(), revision, text, code],
    )
    .unwrap();
}
fn edit(db: &Connection, table: &str, id: Uuid, text: &str) {
    let revision = zapime_data::windows::next_revision(db).unwrap();
    db.execute(
        &format!("UPDATE {table} SET text=?1,rev=?2 WHERE id=?3"),
        params![text, revision, id.to_string()],
    )
    .unwrap();
}
fn read_text(db: &Connection, table: &str, id: Uuid) -> String {
    db.query_row(
        &format!("SELECT text FROM {table} WHERE id=?1"),
        [id.to_string()],
        |r| r.get(0),
    )
    .unwrap()
}
fn count(db: &Connection, sql: &str) -> i64 {
    db.query_row(sql, [], |r| r.get(0)).unwrap()
}

#[test]
fn adding_clipboard_cursor_preserves_frozen_bytes_and_receipts() {
    let a = fixture();
    let key = Material::generate(Uuid::new_v4()).unwrap();
    let d = Uuid::new_v4();
    let db = database(a.path());
    snippet(&db, Uuid::new_v4(), "ca", "synthetic one");
    snippet(&db, Uuid::new_v4(), "cb", "synthetic two");
    bind(a.path(), &key);
    pull(a.path(), &key, 3, 0, &[]);
    let first = change(&stage(a.path(), &key, 3, d), key.profile, d, 1);
    ack(a.path(), &key, &first);
    pull(a.path(), &key, 3, 0, &[first]);
    let wire = stage(a.path(), &key, 3, d);
    // Reproduce the three-class layout before opening the same database again.
    db.execute_batch(
        "DROP TRIGGER w8_insert_5; DROP TRIGGER w8_update_5;
 DROP TRIGGER w8_remove_5; DROP TRIGGER w8_delete_5;
 DELETE FROM w8_cursors WHERE kind=5;",
    )
    .unwrap();
    db.execute("INSERT INTO library_records(id,rev,kind,text,created,expires) VALUES(?1,3,'clip','synthetic',1,4102444800000)",[Uuid::new_v4().to_string()]).unwrap();
    bind(a.path(), &key);
    assert_eq!(status(a.path(), &key, 3)["cursor"], 1);
    assert_eq!(status(a.path(), &key, 5)["pending"], 1);
    assert_eq!(stage(a.path(), &key, 3, d), wire);
    assert_eq!(
        count(&db, "SELECT count(*) FROM w8_staged WHERE ack_revision=1"),
        1
    );
    assert_eq!(
        count(&db, "SELECT count(*) FROM w8_pending WHERE kind=3"),
        1
    );
}

#[test]
fn selected_clipboard_and_switch_preflight() {
    let a = fixture();
    let b = fixture();
    let key = Material::generate(Uuid::new_v4()).unwrap();
    let check = |q: Value| windows::preflight(a.path(), key.profile, &q).unwrap();
    assert_eq!(check(json!({"op":"preflight"}))["bound"], false);
    assert_eq!(check(json!({"op":"pending_count"}))["pending"], 0);
    let db = database(a.path());
    let id = Uuid::new_v4().to_string();
    db.execute("INSERT INTO library_records(id,rev,kind,text,created,expires,pinned) VALUES(?1,1,'clip','synthetic',1,4102444800000,1)",[&id]).unwrap();
    bind(a.path(), &key);
    bind(b.path(), &key);
    assert_eq!(check(json!({"op":"preflight"}))["bound"], true);
    assert_eq!(
        check(json!({"op":"pending_count","kinds":[1,3,4]}))["pending"],
        0
    );
    assert_eq!(check(json!({"op":"pending_count"}))["pending"], 1);
    pull(a.path(), &key, 5, 0, &[]);
    let d = Uuid::new_v4();
    let c = change(&stage(a.path(), &key, 5, d), key.profile, d, 1);
    ack(a.path(), &key, &c);
    pull(b.path(), &key, 5, 0, &[c]);
    assert_eq!(count(&database(b.path()),"SELECT count(*) FROM library_records WHERE kind='clip' AND pinned=1 AND expires=4102444800000 AND text='synthetic'"),1);
    assert_eq!(check(json!({"op":"pending_count"}))["pending"], 0);
}

#[test]
fn categories_freeze_ack_and_learning_privacy() {
    let a = fixture();
    let b = fixture();
    let account = Uuid::new_v4();
    let key = Material::generate(account).unwrap();
    let da = Uuid::new_v4();
    let db = database(a.path());
    let manual = Uuid::new_v4();
    let learned = Uuid::new_v4();
    word(&db, manual, "nihao", "你好", false);
    word(&db, learned, "ceshi", "测试", true);
    snippet(&db, Uuid::new_v4(), "cs", "合成短语");
    for (kind, origin) in [("clip", ""), ("favorite", "synthetic-origin")] {
        db.execute("INSERT INTO library_records(id,rev,kind,text,created,origin) VALUES (?1,1,?2,'合成资料',1,?3)",
            params![Uuid::new_v4().to_string(),kind,origin]).unwrap();
    }
    bind(a.path(), &key);
    bind(b.path(), &key);
    assert_eq!(status(a.path(), &key, 1)["pending"], 1);
    assert_eq!(status(a.path(), &key, 3)["pending"], 1);
    assert_eq!(status(a.path(), &key, 4)["pending"], 1);
    assert_eq!(count(&db, "SELECT count(*) FROM w8_pending"), 3);
    assert!(windows::check_account(a.path(), Uuid::new_v4()).is_err());
    assert!(windows::handle(
        a.path(),
        account,
        &Material::generate(account).unwrap(),
        &json!({"op":"status"}),
        b""
    )
    .is_err());
    assert!(matches!(
        windows::handle(
            a.path(),
            account,
            &key,
            &json!({"op":"stage","kind":1,"device_id":da}),
            b""
        ),
        Err(windows::Error::PullRequired)
    ));
    pull(a.path(), &key, 1, 0, &[]);
    let first = stage(a.path(), &key, 1, da);
    let change1 = change(&first, account, da, 1);
    edit(&db, "library_records", manual, "您好");
    assert_eq!(stage(a.path(), &key, 1, da), first);
    assert!(matches!(
        windows::handle(
            a.path(),
            account,
            &key,
            &json!({"op":"stage","kind":1,"device_id":Uuid::new_v4()}),
            b""
        ),
        Err(windows::Error::FrozenDevice)
    ));
    let bad_ack = json!({"op":"ack","kind":1,"device_id":Uuid::new_v4(),"operation_id":change1.operation.operation_id});
    assert!(windows::handle(
        a.path(),
        account,
        &key,
        &bad_ack,
        &serde_json::to_vec(&change1).unwrap()
    )
    .is_err());
    assert_eq!(ack(a.path(), &key, &change1)["revision"], 1);
    assert_eq!(ack(a.path(), &key, &change1)["revision"], 1);
    assert_eq!(status(a.path(), &key, 1)["cursor"], 0);
    assert_eq!(status(a.path(), &key, 1)["pending"], 1);
    assert_eq!(
        pull(a.path(), &key, 1, 0, std::slice::from_ref(&change1))["echoed"],
        1
    );
    assert_eq!(pull(b.path(), &key, 1, 0, &[change1])["applied"], 1);
    let peer = database(b.path());
    assert_eq!(read_text(&peer, "library_records", manual), "你好");
    assert_eq!(read_text(&db, "library_records", manual), "您好");
    let change2 = change(&stage(a.path(), &key, 1, da), account, da, 3);
    assert_eq!(change2.operation.base_revision, 1);
    ack(a.path(), &key, &change2);
    pull(a.path(), &key, 1, 1, std::slice::from_ref(&change2));
    pull(b.path(), &key, 1, 1, &[change2]);
    assert_eq!(read_text(&peer, "library_records", manual), "您好");
    assert_eq!(status(a.path(), &key, 1)["cursor"], 2);
    assert_eq!(status(a.path(), &key, 3)["cursor"], 0);
    assert_eq!(status(a.path(), &key, 4)["cursor"], 0);
    db.execute(
        "UPDATE library_records SET used=100,confirmed=100,confirmations=6 WHERE id=?1",
        [learned.to_string()],
    )
    .unwrap();
    db.execute(
        "DELETE FROM library_records WHERE id=?1",
        [learned.to_string()],
    )
    .unwrap();
    word(&db, Uuid::new_v4(), "shuru", "输入", true);
    assert_eq!(status(a.path(), &key, 1)["pending"], 0);
    assert!(stage(a.path(), &key, 1, da)["wire"].is_null());
}

#[test]
fn explicit_relogin_preserves_wire_and_original_record_author() {
    let dir = fixture();
    let account = Uuid::new_v4();
    let key = Material::generate(account).unwrap();
    let old = Uuid::new_v4();
    let new = Uuid::new_v4();
    bind(dir.path(), &key);
    let db = database(dir.path());
    let id = Uuid::new_v4();
    word(&db, id, "nihao", "你好", false);
    pull(dir.path(), &key, 1, 0, &[]);
    let frozen = stage(dir.path(), &key, 1, old);
    let unexpected = change(&frozen, account, new, 1);
    assert!(windows::handle(dir.path(), account, &key,
        &json!({"op":"ack","kind":1,"device_id":new,"operation_id":unexpected.operation.operation_id}),
        &serde_json::to_vec(&unexpected).unwrap()).is_err());
    let retry = call(
        dir.path(),
        &key,
        json!({"op":"stage","kind":1,"device_id":new,
        "replaces":[old]}),
        b"",
    );
    assert_eq!(retry, frozen);
    // A lost ACK is reconciled through the actual new publisher's pull.
    assert_eq!(pull(dir.path(), &key, 1, 0, &[unexpected])["echoed"], 1);
    assert_eq!(status(dir.path(), &key, 1)["pending"], 0);
    assert_eq!(read_text(&db, "library_records", id), "你好");
}

#[test]
fn conflict_stale_freeze_and_local_only_snippet_copy() {
    let a = fixture();
    let b = fixture();
    let account = Uuid::new_v4();
    let key = Material::generate(account).unwrap();
    let da = Uuid::new_v4();
    let dbid = Uuid::new_v4();
    let id = Uuid::new_v4();
    bind(a.path(), &key);
    bind(b.path(), &key);
    let db = database(a.path());
    let peer = database(b.path());
    snippet(&db, id, "cs", "原短语");
    pull(a.path(), &key, 3, 0, &[]);
    let first = change(&stage(a.path(), &key, 3, da), account, da, 1);
    ack(a.path(), &key, &first);
    pull(a.path(), &key, 3, 0, std::slice::from_ref(&first));
    pull(b.path(), &key, 3, 0, &[first]);
    edit(&db, "library_snippets", id, "本机");
    edit(&peer, "library_snippets", id, "远端");
    let local = stage(a.path(), &key, 3, da);
    let remote = change(&stage(b.path(), &key, 3, dbid), account, dbid, 3);
    ack(b.path(), &key, &remote);
    assert_eq!(pull(a.path(), &key, 3, 1, &[remote])["conflicts"], 1);
    assert_eq!(status(a.path(), &key, 3)["frozen"], 0);
    let retained: Vec<u8> = db
        .query_row(
            "SELECT wire FROM w8_staged WHERE operation_id=?1",
            [local["operation_id"].as_str().unwrap()],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(retained, local["wire"].as_str().unwrap().as_bytes());
    let query = json!({"op":"conflicts","kind":3});
    let version = call(a.path(), &key, query.clone(), b"")["rows"][0]["version"].clone();
    edit(&db, "library_snippets", id, "本机新修改");
    let resolve = json!({"op":"resolve","kind":3,"id":id,"version":version,"choice":"both"});
    assert!(matches!(
        windows::handle(a.path(), account, &key, &resolve, b""),
        Err(windows::Error::Stale)
    ));
    let conflict = call(a.path(), &key, query, b"")["rows"][0].clone();
    assert_eq!(conflict["local"]["content"]["text"], "本机新修改");
    assert_eq!(conflict["remote"]["content"]["text"], "远端");
    let resolved = call(
        a.path(),
        &key,
        json!({"op":"resolve","kind":3,"id":id,"version":conflict["version"],"choice":"both"}),
        b"",
    );
    let copy = Uuid::parse_str(resolved["copy_id"].as_str().unwrap()).unwrap();
    assert_eq!(read_text(&db, "library_snippets", id), "本机新修改");
    assert_eq!(read_text(&db, "library_snippets", copy), "远端");
    let copies = call(a.path(), &key, json!({"op":"copies"}), b"");
    assert_eq!(copies["rows"][0]["id"], copy.to_string());
    assert_eq!(status(a.path(), &key, 3)["pending"], 1);
    let pending = change(&stage(a.path(), &key, 3, da), account, da, 4);
    assert_eq!(pending.operation.base_revision, 3);
    assert_eq!(pending.operation.record_id, id);
    ack(a.path(), &key, &pending);
    assert!(stage(a.path(), &key, 3, da)["wire"].is_null());
    call(
        a.path(),
        &key,
        json!({"op":"repair_snippet","id":copy,"rev":copies["rows"][0]["rev"],"code":"new"}),
        b"",
    );
    assert_eq!(status(a.path(), &key, 3)["pending"], 1);
    let copy_change = change(&stage(a.path(), &key, 3, da), account, da, 5);
    assert_eq!(copy_change.operation.record_id, copy);
    assert_eq!(copy_change.operation.base_revision, 0);
    assert_eq!(
        call(a.path(), &key, json!({"op":"copies"}), b"")["total"],
        0
    );
}

#[test]
fn malformed_second_change_rolls_back_and_remote_learning_collision_is_local() {
    let a = fixture();
    let b = fixture();
    let account = Uuid::new_v4();
    let key = Material::generate(account).unwrap();
    let da = Uuid::new_v4();
    let remote_id = Uuid::new_v4();
    let local_id = Uuid::new_v4();
    bind(a.path(), &key);
    bind(b.path(), &key);
    let db = database(a.path());
    let peer = database(b.path());
    word(&db, remote_id, "ceshi", "测试", false);
    word(&peer, local_id, "ceshi", "测试", true);
    pull(a.path(), &key, 1, 0, &[]);
    let first = change(&stage(a.path(), &key, 1, da), account, da, 1);
    ack(a.path(), &key, &first);
    word(&db, Uuid::new_v4(), "nihao", "你好", false);
    let second = change(&stage(a.path(), &key, 1, da), account, da, 2);
    let mut malformed = second.clone();
    let c = &mut malformed.operation.envelope.ciphertext;
    let replacement = if c.starts_with('A') { "B" } else { "A" };
    c.replace_range(..1, replacement);
    assert!(windows::handle(
        b.path(),
        account,
        &key,
        &json!({"op":"pull","kind":1,"after":0}),
        &page(1, 0, &[first.clone(), malformed])
    )
    .is_err());
    assert_eq!(status(b.path(), &key, 1)["cursor"], 0);
    assert_eq!(count(&peer, "SELECT count(*) FROM w8_known"), 0);
    assert_eq!(pull(b.path(), &key, 1, 0, &[first, second])["cursor"], 2);
    assert_eq!(
        count(
            &peer,
            "SELECT count(*) FROM library_records WHERE learned=1 AND confirmations=5"
        ),
        1
    );
    assert_eq!(status(b.path(), &key, 1)["pending"], 0);
    peer.execute(
        "DELETE FROM library_records WHERE id=?1",
        [local_id.to_string()],
    )
    .unwrap();
    pull(b.path(), &key, 1, 2, &[]);
    assert_eq!(read_text(&peer, "library_records", remote_id), "测试");
    assert_eq!(status(b.path(), &key, 1)["pending"], 0);
}

#[test]
fn manual_conversion_and_favorites_have_independent_history() {
    let a = fixture();
    let b = fixture();
    let account = Uuid::new_v4();
    let key = Material::generate(account).unwrap();
    let device = Uuid::new_v4();
    bind(a.path(), &key);
    bind(b.path(), &key);
    pull(a.path(), &key, 1, 0, &[]);
    pull(a.path(), &key, 4, 0, &[]);
    let db = database(a.path());
    let peer = database(b.path());
    let id = Uuid::new_v4();
    let favorite = Uuid::new_v4();
    word(&db, id, "nihao", "你好", false);
    db.execute("INSERT INTO library_records(id,rev,kind,text,created,origin) VALUES (?1,2,'favorite','合成收藏',1,'synthetic-clip-id')",[favorite.to_string()]).unwrap();
    let word_change = change(&stage(a.path(), &key, 1, device), account, device, 1);
    ack(a.path(), &key, &word_change);
    pull(b.path(), &key, 1, 0, &[word_change]);
    let favorite_change = change(&stage(a.path(), &key, 4, device), account, device, 2);
    ack(a.path(), &key, &favorite_change);
    pull(b.path(), &key, 4, 0, &[favorite_change]);
    assert_eq!(read_text(&peer, "library_records", favorite), "合成收藏");
    assert_eq!(status(b.path(), &key, 1)["cursor"], 1);
    assert_eq!(status(b.path(), &key, 4)["cursor"], 1);
    let revision = zapime_data::windows::next_revision(&db).unwrap();
    db.execute(
        "UPDATE library_records SET learned=1,rev=?1,confirmations=5 WHERE id=?2",
        params![revision, id.to_string()],
    )
    .unwrap();
    let tombstone = change(&stage(a.path(), &key, 1, device), account, device, 3);
    assert!(tombstone.operation.deleted);
    assert_eq!(tombstone.operation.record_id, id);
    assert_eq!(tombstone.operation.base_revision, 1);
    ack(a.path(), &key, &tombstone);
    pull(b.path(), &key, 1, 1, &[tombstone]);
    assert_eq!(
        count(
            &peer,
            "SELECT count(*) FROM library_records WHERE kind='word'"
        ),
        0
    );
    assert_eq!(
        count(
            &db,
            "SELECT count(*) FROM library_records WHERE learned=1 AND confirmations=5"
        ),
        1
    );
    assert_eq!(status(a.path(), &key, 1)["pending"], 0);
    db.execute(
        "DELETE FROM library_records WHERE id=?1",
        [favorite.to_string()],
    )
    .unwrap();
    let removed = change(&stage(a.path(), &key, 4, device), account, device, 4);
    assert!(removed.operation.deleted);
    ack(a.path(), &key, &removed);
    pull(b.path(), &key, 4, 1, &[removed]);
    assert_eq!(
        count(
            &peer,
            "SELECT count(*) FROM library_records WHERE kind='favorite'"
        ),
        0
    );
    assert_eq!(status(b.path(), &key, 1)["cursor"], 2);
    assert_eq!(status(b.path(), &key, 4)["cursor"], 2);
    assert_eq!(status(b.path(), &key, 3)["cursor"], 0);
}

#[test]
fn explicit_single_version_conflict_choices() {
    for choice in ["local", "remote"] {
        let a = fixture();
        let b = fixture();
        let account = Uuid::new_v4();
        let key = Material::generate(account).unwrap();
        let device = Uuid::new_v4();
        let peer_device = Uuid::new_v4();
        let id = Uuid::new_v4();
        bind(a.path(), &key);
        bind(b.path(), &key);
        let db = database(a.path());
        let peer = database(b.path());
        snippet(&db, id, "cs", "原短语");
        pull(a.path(), &key, 3, 0, &[]);
        let first = change(&stage(a.path(), &key, 3, device), account, device, 1);
        ack(a.path(), &key, &first);
        pull(a.path(), &key, 3, 0, std::slice::from_ref(&first));
        pull(b.path(), &key, 3, 0, &[first]);
        edit(&db, "library_snippets", id, "本机修改");
        edit(&peer, "library_snippets", id, "远端修改");
        let second = change(
            &stage(b.path(), &key, 3, peer_device),
            account,
            peer_device,
            2,
        );
        ack(b.path(), &key, &second);
        pull(a.path(), &key, 3, 1, &[second]);
        let conflict =
            call(a.path(), &key, json!({"op":"conflicts","kind":3}), b"")["rows"][0].clone();
        call(
            a.path(),
            &key,
            json!({"op":"resolve","kind":3,"id":id,"version":conflict["version"],"choice":choice}),
            b"",
        );
        assert_eq!(status(a.path(), &key, 3)["conflicts"], 0);
        assert_eq!(count(&db, "SELECT count(*) FROM library_snippets"), 1);
        if choice == "local" {
            assert_eq!(read_text(&db, "library_snippets", id), "本机修改");
            let operation = change(&stage(a.path(), &key, 3, device), account, device, 3).operation;
            assert_eq!(operation.base_revision, 2);
        } else {
            assert_eq!(read_text(&db, "library_snippets", id), "远端修改");
            assert!(stage(a.path(), &key, 3, device)["wire"].is_null());
        }
    }
}
