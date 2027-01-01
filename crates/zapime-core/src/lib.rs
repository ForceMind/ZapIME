// SPDX-License-Identifier: GPL-3.0-only
//! ZapIME 的离线会话适配层。解码与候选生成由固定版本的 MSIME 引擎负责。
use msime_engine::{Command, KeyResult, SchemeSet, SchemeType, Session, SessionOptions};
use serde_json::{json, Value};
use std::collections::BTreeMap;
use std::path::Path;
use uuid::Uuid;
use zapime_data::{Content, Record, Store};

#[cfg(target_os = "android")]
mod android;
#[cfg(target_os = "android")]
mod android_sync;
pub mod ffi;
pub mod local_backup;
mod personal;
mod ranking;

pub struct InputSession {
    engine: Session,
    generation: u64,
    composition_revision: u64,
    private: bool,
    nine_key: bool,
    store: Option<Store>,
    personal: BTreeMap<Uuid, Record>,
    updates: Option<zapime_data::CandidateUpdates>,
    ranking: ranking::CandidateRanking,
}

/// Provenance of this reply only; never retained across requests or errors.
#[derive(Clone, Copy)]
enum CommitSource {
    Engine,
    SavedData,
}

impl InputSession {
    /// 调用方在后台准备资源后创建；返回后按键处理无网络与资源下载。
    pub fn open(
        resources: &Path,
        data: &Path,
        cache: &Path,
        private: bool,
    ) -> Result<Self, String> {
        let paths = msime_engine::prepare_runtime_paths(resources, data, cache, "zapime-v1")
            .map_err(|_| "resource_preparation_failed")?;
        let mut options = SessionOptions::new(paths);
        options.enabled_schemes = SchemeSet::of(&[SchemeType::Quanpin]);
        options.helpcode = false;
        options.learning = !private;
        options.personal_context = !private;
        let mut engine = Session::new(options).map_err(|_| "session_open_failed")?;
        engine.set_cloud_candidates_enabled(false);
        let store = if private {
            None
        } else {
            let mut store =
                Store::open(&data.join("personal.sqlite3")).map_err(|_| "personal_store_failed")?;
            let device = store.device_id().map_err(|_| "personal_store_failed")?;
            let now = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_millis().min(u64::MAX as u128) as u64)
                .unwrap_or(0);
            store
                .expire_clipboard(now, device)
                .map_err(|_| "personal_store_failed")?;
            Some(store)
        };
        let updates = store.as_ref().and_then(Store::watch_candidates);
        let personal = match &store {
            Some(store) => personal::load(store).map_err(|_| "personal_store_failed")?,
            None => BTreeMap::new(),
        };
        Ok(Self {
            store,
            personal,
            updates,
            engine,
            generation: 0,
            composition_revision: 0,
            private,
            nine_key: false,
            ranking: ranking::CandidateRanking::new(!private),
        })
    }

    /// 单线程串行调用；候选选择必须携带显示时的代次，拒绝过期点击。
    pub fn request(&mut self, request: &Value) -> Value {
        // 推理只返回已有行的排列；应用仍在会话所属线程完成。
        match request["op"].as_str() {
            Some("candidate_ranking") => return self.configure_ranking(request),
            Some("candidate_rank") => return self.apply_ranking(request),
            _ => {}
        }
        if request["op"] == "personal_pin" {
            if self.private {
                return json!({"error":"private_session"});
            }
            let index = match self.resolve_selection(request) {
                Ok(index) => index,
                Err(error) => return json!({"error":error}),
            };
            let Some((text, engine_index)) = self.display_candidates().get(index).cloned() else {
                return json!({"error":"invalid_candidate"});
            };
            let snapshot = self.engine.snapshot();
            let mut code = snapshot.editing_text.clone();
            if self.engine.grid_composing() {
                if let Some(item) = engine_index.and_then(|n| snapshot.candidates.get(n)) {
                    if item.pinyin.len() < snapshot.editing_text.len() {
                        return json!({"error":"partial_candidate"});
                    }
                    if !item.canonical_pinyin.is_empty() {
                        code = item.canonical_pinyin.replace('\'', "");
                    }
                } else if let Some(personal_code) = self.personal.values().find_map(|record| {
                    let (personal_code, personal_text) = match &record.content {
                        Content::Dictionary { code, text, .. }
                        | Content::CandidateRule { code, text, .. }
                        | Content::Snippet { code, text, .. } => (code, text),
                        _ => return None,
                    };
                    (personal_text == &text && nine_key_matches(personal_code, &snapshot.preedit))
                        .then_some(personal_code)
                }) {
                    code = personal_code.clone();
                }
            }
            if code.is_empty() {
                return json!({"error":"invalid_record"});
            }
            let existing=self.personal.values().find(|record| matches!(&record.content,Content::CandidateRule{scheme,code:old_code,position,..} if scheme=="pinyin" && old_code==&code && *position==1));
            let (id, revision) = existing
                .map(|r| (r.id, r.revision))
                .unwrap_or((Uuid::new_v4(), 0));
            return self.request(&json!({"op":"personal_edit","id":id,"operation_id":Uuid::new_v4(),"expected_revision":revision,"content":{"type":"candidate_rule","scheme":"pinyin","code":code,"text":text,"position":1}}));
        }
        let mut commit_source = CommitSource::Engine;
        let result = match request["op"].as_str().unwrap_or("") {
            "layout" => {
                let enabled = match request["name"].as_str() {
                    Some("nine_key") => true,
                    Some("qwerty") => false,
                    _ => return json!({"error":"invalid_layout"}),
                };
                if !self.engine.snapshot().preedit.is_empty() {
                    return json!({"error":"composition_active"});
                }
                self.engine.set_nine_key_enabled(enabled);
                self.nine_key = enabled;
                KeyResult::handled()
            }
            "nine_spelling" => {
                // Pure candidate ranking never changes spelling choices. A
                // displayed reading remains valid within its input revision.
                let current = match request.get("composition_revision") {
                    Some(revision) => revision.as_u64() == Some(self.composition_revision),
                    None => request["generation"].as_u64() == Some(self.generation),
                };
                if !current {
                    return json!({"error":"stale_generation"});
                }
                let index = request["index"]
                    .as_u64()
                    .and_then(|n| usize::try_from(n).ok());
                let Some(index) = index.filter(|n| {
                    self.nine_key && *n < self.engine.snapshot().nine_key_spellings.len()
                }) else {
                    return json!({"error":"invalid_spelling"});
                };
                self.engine.choose_nine_key_spelling(index)
            }
            "key" => {
                let Some(text) = request["text"]
                    .as_str()
                    .filter(|s| s.len() == 1 && s.is_ascii())
                else {
                    return json!({"error":"invalid_key"});
                };
                let byte = text.as_bytes()[0];
                if byte.is_ascii_alphabetic()
                    || byte == b'\''
                    || (self.nine_key && (b'2'..=b'9').contains(&byte))
                {
                    // The normal key reply advances both generation counters
                    // and invalidates ranking. Never change a visible mapping
                    // between a view and its selection, even during a pull.
                    self.receive_candidates();
                    self.engine.character(byte, false)
                } else {
                    // 标点隐式提交也使用用户看见的首选；部分候选继续由原引擎处理。
                    let visible = self.visible_candidate_index(request);
                    let index = visible.unwrap_or(0);
                    if (self.ranking.applied() || visible.is_some())
                        && self.display_answers_key(index)
                    {
                        let (mut selected, source) = self.select_display(index);
                        commit_source = source;
                        let punctuation = self.engine.punctuation(byte);
                        if let Some(text) = punctuation.commit {
                            selected
                                .commit
                                .get_or_insert_with(String::new)
                                .push_str(&text);
                        }
                        selected.handled |= punctuation.handled;
                        selected.diagnostic = selected.diagnostic.or(punctuation.diagnostic);
                        selected
                    } else {
                        self.engine.punctuation(byte)
                    }
                }
            }
            "command" => {
                let Some(command) = request["name"].as_str().and_then(Command::from_name) else {
                    return json!({"error":"invalid_command"});
                };
                if command == Command::CommitCandidate && !self.display_candidates().is_empty() {
                    // 未改变输入的后台重排不能改变已看见的空格首选；快速连打
                    // 已推进输入代时按最新输入提交，不能把空格当过期点击丢掉。
                    let index = self.visible_candidate_index(request).unwrap_or(0);
                    let (result, source) = self.select_display(index);
                    commit_source = source;
                    result
                } else {
                    self.engine.command(command)
                }
            }
            "select" => {
                let index = match self.resolve_selection(request) {
                    Ok(index) => index,
                    Err(error) => return json!({"error":error}),
                };
                let (result, source) = self.select_display(index);
                commit_source = source;
                result
            }
            "personal_edit" => {
                let Some(store) = self.store.as_mut() else {
                    return json!({"error":"private_session"});
                };
                let id = request["id"].as_str().and_then(|s| Uuid::parse_str(s).ok());
                let operation = request["operation_id"]
                    .as_str()
                    .and_then(|s| Uuid::parse_str(s).ok());
                let revision = request["expected_revision"].as_u64();
                let content = serde_json::from_value::<Content>(request["content"].clone());
                let (Some(id), Some(operation), Some(revision), Ok(content)) =
                    (id, operation, revision, content)
                else {
                    return json!({"error":"invalid_record"});
                };
                let Ok(device) = store.device_id() else {
                    return json!({"error":"personal_store_failed"});
                };
                if let Err(error) = store.edit(
                    operation,
                    id,
                    revision,
                    device,
                    content,
                    request["deleted"].as_bool().unwrap_or(false),
                ) {
                    return json!({"error": error.to_string()});
                }
                let Ok(personal) = personal::load(store) else {
                    return json!({"error":"personal_store_failed"});
                };
                self.personal = personal;
                KeyResult::handled()
            }
            "personal_export" => {
                let Some(store) = &self.store else {
                    return json!({"error":"private_session"});
                };
                return match store.export_plaintext() {
                    Ok(bytes) => json!({"archive":String::from_utf8_lossy(&bytes)}),
                    Err(error) => json!({"error":error.to_string()}),
                };
            }
            "personal_import" => {
                let Some(store) = self.store.as_mut() else {
                    return json!({"error":"private_session"});
                };
                let Some(archive) = request["archive"].as_str() else {
                    return json!({"error":"invalid_archive"});
                };
                if let Err(error) = store.restore_plaintext(archive.as_bytes()) {
                    return json!({"error":error.to_string()});
                }
                let Ok(personal) = personal::load(store) else {
                    return json!({"error":"personal_store_failed"});
                };
                self.personal = personal;
                KeyResult::handled()
            }
            "personal_query" => return self.query_personal(request),
            "personal_commit" => match self.commit_personal(request) {
                Ok(result) => {
                    commit_source = CommitSource::SavedData;
                    result
                }
                Err(error) => return json!({"error":error}),
            },
            "personal_action" => match self.act_personal(request) {
                Ok(result) => result,
                Err(error) => return json!({"error":error}),
            },
            // Explicit settings-worker refresh. Never add disk reads to key/view paths.
            "personal_reload" => {
                let Some(store) = &self.store else {
                    return json!({"error":"private_session"});
                };
                if !self.engine.snapshot().preedit.is_empty() {
                    return json!({"error":"composition_active"});
                }
                let Ok(personal) = personal::load(store) else {
                    return json!({"error":"personal_store_failed"});
                };
                self.personal = personal;
                self.ranking.invalidate();
                self.generation += 1;
                self.composition_revision += 1;
                return json!({"records":self.personal.values().collect::<Vec<_>>()});
            }
            "personal_list" => return json!({"records":self.personal.values().collect::<Vec<_>>()}),
            "reset" => self.engine.command(Command::Cancel),
            "view" => return self.view(KeyResult::handled(), CommitSource::Engine),
            _ => return json!({"error":"unknown_operation"}),
        };
        self.ranking.invalidate();
        self.generation += 1;
        self.composition_revision += 1;
        self.view(result, commit_source)
    }

    // 自定义条目只在整段编码精确匹配时覆盖；其余拼音解码继续走原引擎。
    fn base_display_candidates(&self) -> Vec<(String, Option<usize>)> {
        let snapshot = self.engine.snapshot();
        let mut rows: Vec<_> = snapshot
            .candidates
            .iter()
            .enumerate()
            .map(|(i, w)| (w.word.clone(), Some(i)))
            .collect();
        if snapshot.editing_text.is_empty() {
            rows.truncate(40);
            return rows;
        }
        let matches = |code: &str| {
            if self.engine.grid_composing() {
                nine_key_matches(code, &snapshot.preedit)
            } else {
                code == snapshot.editing_text || code == snapshot.normalized_segmentation
            }
        };
        let mut additions = Vec::new();
        let mut rules = Vec::new();
        for record in self.personal.values() {
            match &record.content {
                Content::Dictionary {
                    scheme,
                    code,
                    text,
                    weight,
                } if scheme == "pinyin" && matches(code) => additions.push((text.clone(), *weight)),
                Content::Snippet { code, text, .. } if matches(code) => {
                    additions.push((text.clone(), i64::MAX))
                }
                Content::CandidateRule {
                    scheme,
                    code,
                    text,
                    position,
                } if scheme == "pinyin" && matches(code) => rules.push((text.clone(), *position)),
                _ => {}
            }
        }
        additions.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.cmp(&b.0)));
        for (text, _) in additions.into_iter().rev() {
            rows.retain(|row| row.0 != text);
            rows.insert(0, (text, None));
        }
        rules.sort_by(|a, b| a.1.cmp(&b.1).then(a.0.cmp(&b.0)));
        for (text, position) in rules {
            let existing = rows
                .iter()
                .find(|row| row.0 == text)
                .cloned()
                .unwrap_or((text.clone(), None));
            rows.retain(|row| row.0 != text);
            let index = usize::from(position - 1).min(rows.len());
            rows.insert(index, existing);
        }
        rows.truncate(40);
        rows
    }

    fn display_candidates(&self) -> Vec<(String, Option<usize>)> {
        // Freeze personal rules, deduplication and the visible-page boundary
        // before ranking. An off-page engine row must never displace a visible
        // identity while the composition revision remains unchanged.
        let mut rows = self.base_display_candidates();
        self.ranking.reorder(&mut rows);
        rows
    }
    fn select_display(&mut self, index: usize) -> (KeyResult, CommitSource) {
        match self.display_candidates().get(index).cloned() {
            Some((_, Some(engine_index))) => {
                (self.engine.select(engine_index), CommitSource::Engine)
            }
            Some((text, None)) => {
                self.engine.command(Command::Cancel);
                (KeyResult::committed(text), CommitSource::SavedData)
            }
            None => (KeyResult::unhandled(), CommitSource::Engine),
        }
    }

    fn view(&self, result: KeyResult, source: CommitSource) -> Value {
        let snapshot = self.engine.snapshot();
        let rows = self.display_candidates();
        // A candidate rule may only reorder an existing engine row. Keep that
        // row's engine identity; injected dictionary/snippet/rule text has no
        // engine index and is saved data, even if its text happens to match.
        let commit_source = if result.commit.as_ref().is_some_and(|text| !text.is_empty()) {
            match source {
                CommitSource::Engine => "engine",
                CommitSource::SavedData => "saved_data",
            }
        } else {
            "none"
        };
        json!({
            "generation": self.generation,
            "composition_revision": self.composition_revision,
            "handled": result.handled,
            "commit": result.commit,
            "commit_source": commit_source,
            "preedit": snapshot.preedit,
            "candidates": rows.iter().map(|row|&row.0).collect::<Vec<_>>(),
            "candidate_ids": rows.iter().enumerate().map(|(index,row)|ranking::row_id(index,row.1)).collect::<Vec<_>>(),
            "ranking": self.ranking.view(&snapshot, &self.rankable_indices(&snapshot)),
            "code": snapshot.editing_text,
            "private": self.private,
            "layout": if self.nine_key {"nine_key"} else {"qwerty"},
            "spellings": snapshot.nine_key_spellings,
            "reading": snapshot.nine_key_reading
        })
    }
}

// Compare the whole personal code with the grid's displayed locked letters and
// ambiguous digits. Explicit spelling choices remain constraints, not just hints.
fn nine_key_matches(code: &str, preedit: &str) -> bool {
    let letters: Vec<_> = code.bytes().filter(|b| *b != b'\'').collect();
    let pattern: Vec<_> = preedit.bytes().filter(|b| *b != b'\'').collect();
    !letters.is_empty()
        && letters.len() == pattern.len()
        && letters.iter().zip(pattern).all(|(&letter, key)| {
            let digit = match letter {
                b'a'..=b'c' => b'2',
                b'd'..=b'f' => b'3',
                b'g'..=b'i' => b'4',
                b'j'..=b'l' => b'5',
                b'm'..=b'o' => b'6',
                b'p'..=b's' => b'7',
                b't'..=b'v' => b'8',
                b'w'..=b'z' => b'9',
                _ => 0,
            };
            letter == key || (digit != 0 && digit == key)
        })
}
