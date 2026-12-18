// SPDX-License-Identifier: GPL-3.0-only
use serde_json::json;
use uuid::Uuid;
use zapime_data::{Content, Record, Store};
use zapime_sync::{
    apply_scoped_workspace_page, client,
    workspace::{self, Material},
    Change,
};

fn store(dir: &tempfile::TempDir, name: &str, key: &Material) -> Store {
    let path = dir.path().join(name);
    drop(Store::open(&path).unwrap());
    workspace::prepare(&path, key.profile, key).unwrap();
    Store::open(&path).unwrap()
}
fn add(s: &mut Store, id: Uuid, revision: u64, content: Content) -> Record {
    let author = s.device_id().unwrap();
    s.edit(Uuid::new_v4(), id, revision, author, content, false)
        .unwrap()
}
fn dictionary(text: &str) -> Content {
    Content::Dictionary {
        scheme: "pinyin".into(),
        code: "nihao".into(),
        text: text.into(),
        weight: 1,
    }
}
fn snippet(text: &str) -> Content {
    Content::Snippet {
        code: "cs".into(),
        text: text.into(),
        tags: vec![],
    }
}
fn upload(s: &mut Store, key: &Material, kind: u8, revision: u64) -> Change {
    let bytes = client::stage_next_scoped(s, key.profile, key, kind)
        .unwrap()
        .unwrap();
    let device = s.device_id().unwrap();
    let change = Change {
        account_id: key.profile,
        device_id: device,
        revision,
        operation: bytes,
    };
    client::acknowledge(
        s,
        key.profile,
        device,
        key,
        &change.operation,
        &serde_json::to_vec(&change).unwrap(),
    )
    .unwrap();
    change
}
fn pull(
    s: &mut Store,
    key: &Material,
    kind: u8,
    after: u64,
    changes: &[Change],
) -> Result<u64, zapime_sync::Error> {
    let next = after + changes.len() as u64;
    let body = serde_json::to_vec(
        &json!({"kind":kind,"after":after,"head":next,"next_cursor":next,"changes":changes}),
    )
    .unwrap();
    apply_scoped_workspace_page(s, key, kind, after, &body).map(|(report, _)| report.cursor)
}
#[test]
fn selected_categories_have_independent_authoritative_cursors_and_frozen_requests() {
    let dir = tempfile::tempdir().unwrap();
    let key = Material::generate(Uuid::new_v4()).unwrap();
    let mut a = store(&dir, "a.sqlite3", &key);
    let mut b = store(&dir, "b.sqlite3", &key);
    let word = Uuid::new_v4();
    let short = Uuid::new_v4();
    let clip = Uuid::new_v4();
    add(&mut a, word, 0, dictionary("你好"));
    add(
        &mut a,
        clip,
        0,
        Content::Clipboard {
            text: "本机临时".into(),
            expires_at_ms: 777,
            pinned: false,
        },
    );
    add(&mut a, short, 0, snippet("合成短语"));
    let w = upload(&mut a, &key, 1, 1);
    let s = upload(&mut a, &key, 3, 2);
    assert_eq!(a.pending_count().unwrap(), 1);
    assert!(client::stage_next_scoped(&mut a, key.profile, &key, 3)
        .unwrap()
        .is_none());
    assert!(client::stage_next_scoped(&mut a, key.profile, &key, 5).is_err());
    assert!(pull(&mut b, &key, 3, 0, std::slice::from_ref(&w)).is_err());
    assert!(b.records(false).unwrap().is_empty());
    assert_eq!(
        pull(&mut b, &key, 3, 0, std::slice::from_ref(&s)).unwrap(),
        1
    );
    assert_eq!(b.records(false).unwrap()[0].id, short);
    assert_eq!(
        client::scoped_cursor(&mut b, key.profile, &key, 1).unwrap(),
        0
    );
    assert_eq!(client::pull_cursor(&mut b, key.profile, &key).unwrap(), 0);
    assert_eq!(
        pull(&mut b, &key, 1, 0, std::slice::from_ref(&w)).unwrap(),
        1
    );
    assert_eq!(b.records(false).unwrap().len(), 2);
    // Explicit legacy transport replays matching receipts only, even when a
    // category was already transferred. No duplicate local writes occur.
    let body = serde_json::to_vec(&json!({"head":2,"next_cursor":2,"changes":[w,s]})).unwrap();
    assert_eq!(
        client::apply_page(&mut b, key.profile, &key, 0, &body)
            .unwrap()
            .unchanged,
        2
    );
    assert_eq!(client::pull_cursor(&mut b, key.profile, &key).unwrap(), 2);
}

#[test]
fn scoped_conflict_choice_preserves_local_until_authenticated_resolution_and_holds_shortcut_copy() {
    let dir = tempfile::tempdir().unwrap();
    let key = Material::generate(Uuid::new_v4()).unwrap();
    let mut a = store(&dir, "a.sqlite3", &key);
    let mut b = store(&dir, "b.sqlite3", &key);
    let id = Uuid::new_v4();
    add(&mut a, id, 0, snippet("原版本"));
    let initial = upload(&mut a, &key, 3, 1);
    pull(&mut a, &key, 3, 0, std::slice::from_ref(&initial)).unwrap();
    pull(&mut b, &key, 3, 0, &[initial]).unwrap();
    add(&mut a, id, 1, snippet("云端修改"));
    let remote = upload(&mut a, &key, 3, 4);
    let local = add(&mut b, id, 1, snippet("本机修改"));
    let frozen = client::stage_next_scoped(&mut b, key.profile, &key, 3)
        .unwrap()
        .unwrap();
    assert!(pull(&mut b, &key, 3, 1, std::slice::from_ref(&remote)).is_err());
    assert_eq!(
        client::scoped_cursor(&mut b, key.profile, &key, 3).unwrap(),
        1
    );
    assert_eq!(b.records(false).unwrap()[0], local);
    assert!(
        client::stage_next_scoped(&mut b, key.profile, &key, 3)
            .unwrap()
            .unwrap()
            == frozen
    );
    let item = client::scoped_conflicts(&mut b, key.profile, &key, 3)
        .unwrap()
        .pop()
        .unwrap();
    client::choose_scoped_conflict(&mut b, key.profile, &key, &item.token, "both").unwrap();
    assert_eq!(b.records(false).unwrap()[0], local);
    assert_eq!(pull(&mut b, &key, 3, 1, &[remote]).unwrap(), 2);
    assert_eq!(b.records(false).unwrap()[0].content, snippet("云端修改"));
    assert!(client::stage_next_scoped(&mut b, key.profile, &key, 3)
        .unwrap()
        .is_none());
    let copy = client::scoped_local_copies(&mut b, key.profile, &key)
        .unwrap()
        .pop()
        .unwrap();
    assert_eq!(copy.record, local);
    client::assign_scoped_snippet_copy(&mut b, key.profile, &key, copy.id, "cs2".into()).unwrap();
    assert!(client::scoped_local_copies(&mut b, key.profile, &key)
        .unwrap()
        .is_empty());
    let next = client::stage_next_scoped(&mut b, key.profile, &key, 3)
        .unwrap()
        .unwrap();
    assert_ne!(next.operation_id, frozen.operation_id);
    assert_eq!(next.record_id, copy.id);
}
