// SPDX-License-Identifier: GPL-3.0-only
//! Authenticate complete pages before transactional application. No network or key storage.
#![forbid(unsafe_code)]
pub mod client;
pub mod workspace;

use serde::{
    de::{SeqAccess, Visitor},
    Deserialize, Deserializer, Serialize,
};
use uuid::Uuid;
use zapime_crypto::{Binding, SecretKey};
use zapime_data::{
    pull::{ApplyReport, RemoteRecord},
    quarantine::{FailureKind, RetainedPull, RetainedSummary},
    sync::{UploadOperation, WorkspaceBinding},
    Record, Store,
};

const MAX_PAGE: usize = zapime_data::quarantine::MAX_PAGE_BYTES;
#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("invalid_pull_response")]
    Invalid,
    #[error("sync_key_unavailable")]
    KeyUnavailable,
    #[error("sync_authentication_failed")]
    Authentication,
    #[error(transparent)]
    Data(#[from] zapime_data::Error),
}
#[derive(Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Change {
    pub account_id: Uuid,
    /// Server-reported publisher, not an AEAD-authenticated author identity.
    pub device_id: Uuid,
    pub revision: u64,
    pub operation: UploadOperation,
}
#[derive(Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Page {
    #[serde(deserialize_with = "bounded_changes")]
    pub changes: Vec<Change>,
    pub next_cursor: u64,
    pub head: u64,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ScopedPage {
    kind: u8,
    after: u64,
    next_cursor: u64,
    head: u64,
    #[serde(deserialize_with = "bounded_changes")]
    changes: Vec<Change>,
}
fn bounded_changes<'de, D: Deserializer<'de>>(deserializer: D) -> Result<Vec<Change>, D::Error> {
    struct Bounded;
    impl<'de> Visitor<'de> for Bounded {
        type Value = Vec<Change>;
        fn expecting(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
            f.write_str("at most 100 encrypted changes")
        }
        fn visit_seq<A: SeqAccess<'de>>(self, mut sequence: A) -> Result<Self::Value, A::Error> {
            let mut changes = Vec::new();
            while let Some(change) = sequence.next_element()? {
                if changes.len() == 100 {
                    return Err(serde::de::Error::custom("too_many_changes"));
                }
                changes.push(change);
            }
            Ok(changes)
        }
    }
    deserializer.deserialize_seq(Bounded)
}
fn parse_page(profile: Uuid, after: u64, bytes: &[u8]) -> Result<Page, Error> {
    if bytes.len() > MAX_PAGE || profile.is_nil() {
        return Err(Error::Invalid);
    }
    let page: Page = serde_json::from_slice(bytes).map_err(|_| Error::Invalid)?;
    if after > i64::MAX as u64
        || page.head > i64::MAX as u64
        || after.checked_add(page.changes.len() as u64) != Some(page.next_cursor)
        || page.next_cursor > page.head
        || (page.changes.is_empty() && page.head != after)
    {
        return Err(Error::Invalid);
    }
    for (index, change) in page.changes.iter().enumerate() {
        if change.account_id != profile
            || change.device_id.is_nil()
            || change.revision != after + index as u64 + 1
            || change.operation.base_revision >= change.revision
        {
            return Err(Error::Invalid);
        }
        change.operation.to_wire()?;
    }
    Ok(page)
}

#[derive(Debug)]
pub enum Retention {
    Saved(RetainedSummary),
    NotEligible,
    Failed(zapime_data::Error),
}
#[derive(Debug, thiserror::Error)]
#[error("{cause}")]
pub struct PreservedError {
    #[source]
    pub cause: Box<Error>,
    pub retention: Retention,
}
/// Opt-in durable failure preservation. Retention success never means the body
/// is trusted or the conflict resolved. Canonical records/cursor stay rolled back.
pub fn apply_encrypted_page_preserving_failure<'key, F>(
    store: &mut Store,
    profile: Uuid,
    after: u64,
    bytes: &[u8],
    key_for: F,
) -> Result<ApplyReport, PreservedError>
where
    F: FnMut(Uuid) -> Option<&'key SecretKey>,
{
    apply_encrypted_page_in_scope(store, profile, after, bytes, key_for, None)
        .map_err(|cause| preserve_page_failure(store, profile, after, bytes, cause))
}

fn preserve_page_failure(
    store: &mut Store,
    profile: Uuid,
    after: u64,
    bytes: &[u8],
    cause: Error,
) -> PreservedError {
    let reason = match &cause {
        Error::KeyUnavailable => Some(FailureKind::MissingKey),
        Error::Authentication => Some(FailureKind::Authentication),
        Error::Invalid | Error::Data(zapime_data::Error::Invalid | zapime_data::Error::Json(_)) => {
            Some(FailureKind::InvalidPayload)
        }
        Error::Data(
            zapime_data::Error::SyncLocalConflict
            | zapime_data::Error::PositionConflict
            | zapime_data::Error::Duplicate,
        ) => Some(FailureKind::LocalConflict),
        Error::Data(zapime_data::Error::SyncHistory) => Some(FailureKind::History),
        _ => None,
    };
    let retention = match reason {
        Some(reason) if parse_page(profile, after, bytes).is_ok_and(|p| !p.changes.is_empty()) => {
            match std::str::from_utf8(bytes)
                .map_err(|_| zapime_data::Error::Invalid)
                .and_then(|wire| store.retain_failed_pull(profile, after, reason, wire))
            {
                Ok(summary) => Retention::Saved(summary),
                Err(error) => Retention::Failed(error),
            }
        }
        _ => Retention::NotEligible,
    };
    PreservedError {
        cause: Box::new(cause),
        retention,
    }
}
/// Portable ciphertext bundle, separate from the records-only plaintext v1 archive.
/// Its checksum detects corruption, not authenticity; retry always redoes AEAD.
pub fn export_retained_pull(store: &mut Store, profile: Uuid, id: &str) -> Result<Vec<u8>, Error> {
    let pull = store.retained_pull(profile, id)?.ok_or(Error::Invalid)?;
    serde_json::to_vec(&pull).map_err(|_| Error::Invalid)
}
pub fn import_retained_pull(
    store: &mut Store,
    profile: Uuid,
    bytes: &[u8],
) -> Result<RetainedSummary, Error> {
    if bytes.len() > MAX_PAGE * 2 + 4096 {
        return Err(Error::Invalid);
    }
    let pull: RetainedPull = serde_json::from_slice(bytes).map_err(|_| Error::Invalid)?;
    pull.validate_integrity()?;
    if pull.profile_id != profile
        || parse_page(profile, pull.after_cursor, pull.wire.as_bytes())?
            .changes
            .is_empty()
    {
        return Err(Error::Invalid);
    }
    Ok(store.retain_failed_pull(profile, pull.after_cursor, pull.reason, &pull.wire)?)
}
/// No bare cursor advance, no old success caching, no stored 'verified' flag.
/// Success retains the journal until an explicit per-ID discard/export decision.
pub fn retry_retained_pull<'key, F>(
    store: &mut Store,
    profile: Uuid,
    id: &str,
    key_for: F,
) -> Result<ApplyReport, Error>
where
    F: FnMut(Uuid) -> Option<&'key SecretKey>,
{
    let pull = store.retained_pull(profile, id)?.ok_or(Error::Invalid)?;
    apply_encrypted_page(
        store,
        profile,
        pull.after_cursor,
        pull.wire.as_bytes(),
        key_for,
    )
}
/// key_for resolves already available local keys; it must not perform network I/O.
/// Missing/tampered/misbound changes reject the entire page before any mutation.
/// Local pending/semantic conflicts then reject the storage transaction without
/// advancing cursor. Conflict copies/resolution and HTTP orchestration are pending.
pub fn apply_encrypted_page<'key, F>(
    store: &mut Store,
    profile: Uuid,
    after: u64,
    bytes: &[u8],
    key_for: F,
) -> Result<ApplyReport, Error>
where
    F: FnMut(Uuid) -> Option<&'key SecretKey>,
{
    apply_encrypted_page_in_scope(store, profile, after, bytes, key_for, None)
}

fn apply_workspace_page_preserving_failure(
    store: &mut Store,
    after: u64,
    bytes: &[u8],
    material: &workspace::Material,
) -> Result<ApplyReport, PreservedError> {
    let binding = material.binding();
    apply_encrypted_page_in_scope(
        store,
        binding.profile_id,
        after,
        bytes,
        |key_id| (key_id == binding.key_id).then_some(&material.key),
        Some(&binding),
    )
    .map_err(|cause| preserve_page_failure(store, binding.profile_id, after, bytes, cause))
}

fn apply_encrypted_page_in_scope<'key, F>(
    store: &mut Store,
    profile: Uuid,
    after: u64,
    bytes: &[u8],
    key_for: F,
    workspace: Option<&WorkspaceBinding>,
) -> Result<ApplyReport, Error>
where
    F: FnMut(Uuid) -> Option<&'key SecretKey>,
{
    let page = parse_page(profile, after, bytes)?;
    let verified = authenticate_changes(profile, page.changes, key_for)?;
    match workspace {
        Some(binding) => Ok(store.apply_verified_workspace_pull(
            binding,
            after,
            page.next_cursor,
            page.head,
            &verified,
        )?),
        None => Ok(store.apply_verified_pull(
            profile,
            after,
            page.next_cursor,
            page.head,
            &verified,
        )?),
    }
}

fn authenticate_changes<'key, F>(
    profile: Uuid,
    changes: Vec<Change>,
    mut key_for: F,
) -> Result<Vec<RemoteRecord>, Error>
where
    F: FnMut(Uuid) -> Option<&'key SecretKey>,
{
    let mut verified = Vec::with_capacity(changes.len());
    for change in changes {
        let op = &change.operation;
        let binding = Binding {
            profile_id: profile,
            record_id: op.record_id,
            operation_id: op.operation_id,
            key_id: op.key_id,
            kind: op.kind,
        };
        let key = key_for(op.key_id).ok_or(Error::KeyUnavailable)?;
        let envelope = serde_json::to_vec(&op.envelope).map_err(|_| Error::Invalid)?;
        let plaintext =
            zapime_crypto::open(key, &binding, &envelope).map_err(|_| Error::Authentication)?;
        let record: Record = serde_json::from_slice(&plaintext).map_err(|_| Error::Invalid)?;
        if record.id != op.record_id
            || record.content.kind() != op.kind
            || record.deleted != op.deleted
        {
            return Err(Error::Authentication);
        }
        verified.push(RemoteRecord {
            publisher_id: change.device_id,
            revision: change.revision,
            operation: change.operation,
            record,
        });
    }
    Ok(verified)
}

/// Authenticated per-category page. The ordinal is separate from global
/// revisions; excluded records are never present in the page.
pub fn apply_scoped_workspace_page(
    store: &mut Store,
    material: &workspace::Material,
    kind: u8,
    after: u64,
    bytes: &[u8],
) -> Result<(ApplyReport, u64), Error> {
    let binding = material.binding();
    if bytes.len() > MAX_PAGE || ![1, 3, 4, 5].contains(&kind) || binding.profile_id.is_nil() {
        return Err(Error::Invalid);
    }
    let page: ScopedPage = serde_json::from_slice(bytes).map_err(|_| Error::Invalid)?;
    if page.kind != kind
        || page.after != after
        || page.head > i64::MAX as u64
        || after.checked_add(page.changes.len() as u64) != Some(page.next_cursor)
        || page.next_cursor > page.head
        || (page.changes.is_empty() && page.head != after)
    {
        return Err(Error::Invalid);
    }
    let mut previous = 0;
    for change in &page.changes {
        if change.account_id != binding.profile_id
            || change.device_id.is_nil()
            || change.revision <= previous
            || change.revision > i64::MAX as u64
            || change.operation.kind != kind
            || change.operation.base_revision >= change.revision
        {
            return Err(Error::Invalid);
        }
        previous = change.revision;
        change.operation.to_wire()?;
    }
    let verified = authenticate_changes(binding.profile_id, page.changes, |key| {
        (key == binding.key_id).then_some(&material.key)
    })?;
    let report = store.apply_verified_scoped_pull(
        &binding,
        kind,
        after,
        page.next_cursor,
        page.head,
        &verified,
    )?;
    Ok((report, page.head))
}
