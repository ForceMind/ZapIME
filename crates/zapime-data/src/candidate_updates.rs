// SPDX-License-Identifier: GPL-3.0-only
//! In-process notification of committed candidate changes. Each open keyboard
//! has its own inbox. The registry never owns a session or a database handle.
use crate::{Record, Store};
use std::collections::BTreeMap;
use std::path::PathBuf;
use std::sync::{Arc, LazyLock, Mutex, Weak};
use uuid::Uuid;

static READERS: LazyLock<Mutex<Vec<Weak<Inbox>>>> = LazyLock::new(Mutex::default);

struct Inbox {
    path: PathBuf,
    changes: Mutex<Changes>,
}

#[derive(Default)]
struct Changes {
    // A delayed publisher must not resurrect an already consumed deletion.
    revisions: BTreeMap<Uuid, u64>,
    pending: BTreeMap<Uuid, Record>,
}

pub struct CandidateUpdates(Arc<Inbox>);

impl CandidateUpdates {
    pub fn pending(&self) -> bool {
        self.0
            .changes
            .try_lock()
            .is_ok_and(|changes| !changes.pending.is_empty())
    }

    /// No SQL, waiting on the sync worker, or deserialization on a keystroke.
    /// A publication still in progress is observed at the next boundary.
    pub fn take(&self) -> BTreeMap<Uuid, Record> {
        self.0
            .changes
            .try_lock()
            .map(|mut changes| std::mem::take(&mut changes.pending))
            .unwrap_or_default()
    }
}

impl Store {
    fn candidate_path(&self) -> Option<PathBuf> {
        let path = self.db.path().filter(|p| !p.is_empty())?;
        // A Windows temporary root may use a short name or different casing.
        // Resolve the existing file; never fold case across distinct stores.
        #[cfg(windows)]
        let path = std::fs::canonicalize(path).ok()?;
        #[cfg(not(windows))]
        let path = PathBuf::from(path);
        Some(path)
    }

    /// Subscribe before loading the initial snapshot. Only physical stores
    /// with the same SQLite main filename share committed changes.
    pub fn watch_candidates(&self) -> Option<CandidateUpdates> {
        let path = self.candidate_path()?;
        let inbox = Arc::new(Inbox {
            path,
            changes: Mutex::default(),
        });
        let mut readers = READERS.lock().ok()?;
        readers.retain(|entry| entry.strong_count() != 0);
        readers.push(Arc::downgrade(&inbox));
        Some(CandidateUpdates(inbox))
    }

    pub(crate) fn publish_candidates(&self, records: &[Record]) {
        if records.is_empty() {
            return;
        }
        let Some(path) = self.candidate_path() else {
            return;
        };
        let Ok(readers) = READERS.lock() else { return };
        let targets: Vec<_> = readers
            .iter()
            .filter_map(Weak::upgrade)
            .filter(|inbox| inbox.path == path)
            .collect();
        drop(readers);
        for inbox in targets {
            let Ok(mut changes) = inbox.changes.lock() else {
                continue;
            };
            for record in records {
                if record.content.kind() <= 3
                    && changes
                        .revisions
                        .get(&record.id)
                        .is_none_or(|old| *old < record.revision)
                {
                    changes.revisions.insert(record.id, record.revision);
                    changes.pending.insert(record.id, record.clone());
                }
            }
        }
    }
}
