// SPDX-License-Identifier: GPL-3.0-only
//! ZapIME 的离线会话适配层。解码与候选生成由固定版本的 MSIME 引擎负责。
use msime_engine::{Command, KeyResult, SchemeSet, SchemeType, Session, SessionOptions};
use serde_json::{json, Value};
use std::path::Path;
use uuid::Uuid;
use zapime_data::{Content, Record, Store};

#[cfg(target_os = "android")]
mod android;
pub mod ffi;
mod personal;
#[cfg(target_os = "windows")]
mod windows_candidates;
#[cfg(target_os = "windows")]
mod windows_library;
#[cfg(target_os = "windows")]
mod windows_rank;

pub struct InputSession {
    engine: Session,
    generation: u64,
    private: bool,
    nine_key: bool,
    store: Option<Store>,
    personal: Vec<Record>,
    #[cfg(target_os = "windows")]
    windows_candidates: Option<windows_candidates::WindowsCandidates>,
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
        #[cfg(target_os = "windows")]
        if private {
            options.sentence_alternatives = true;
        }
        #[cfg(target_os = "windows")]
        let windows_candidates = private
            .then(|| windows_candidates::WindowsCandidates::new(options.clone()))
            .transpose()?;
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
        let personal = match &store {
            Some(store) => store.records(false).map_err(|_| "personal_store_failed")?,
            None => Vec::new(),
        };
        Ok(Self {
            store,
            personal,
            #[cfg(target_os = "windows")]
            windows_candidates,
            engine,
            generation: 0,
            private,
            nine_key: false,
        })
    }

    /// 单线程串行调用；候选选择必须携带显示时的代次，拒绝过期点击。
    pub fn request(&mut self, request: &Value) -> Value {
        if request["op"] == "personal_pin" {
            if self.private {
                return json!({"error":"private_session"});
            }
            if request["generation"].as_u64() != Some(self.generation) {
                return json!({"error":"stale_generation"});
            }
            let Some(index) = request["index"]
                .as_u64()
                .and_then(|n| usize::try_from(n).ok())
            else {
                return json!({"error":"invalid_candidate"});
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
                } else if let Some(personal_code) = self.personal.iter().find_map(|record| {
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
            let existing=self.personal.iter().find(|record| matches!(&record.content,Content::CandidateRule{scheme,code:old_code,position,..} if scheme=="pinyin" && old_code==&code && *position==1));
            let (id, revision) = existing
                .map(|r| (r.id, r.revision))
                .unwrap_or((Uuid::new_v4(), 0));
            return self.request(&json!({"op":"personal_edit","id":id,"operation_id":Uuid::new_v4(),"expected_revision":revision,"content":{"type":"candidate_rule","scheme":"pinyin","code":code,"text":text,"position":1}}));
        }
        let result = match request["op"].as_str().unwrap_or("") {
            #[cfg(target_os = "windows")]
            "windows_options" => {
                let Some(candidates) = self.windows_candidates.as_mut().filter(|_| !self.nine_key)
                else {
                    return json!({"error":"unsupported_windows_session"});
                };
                let Some(options) = windows_candidates::Options::parse(request) else {
                    return json!({"error":"invalid_windows_options"});
                };
                let snapshot = self.engine.snapshot();
                if !snapshot.preedit.is_empty() || !snapshot.editing_text.is_empty() {
                    return json!({"error":"composition_active"});
                }
                match candidates.configure(&mut self.engine, options) {
                    Ok(true) => self.generation += 1,
                    Ok(false) => {}
                    Err(error) => return json!({"error":error}),
                }
                return self.view(KeyResult::handled());
            }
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
                if request["generation"].as_u64() != Some(self.generation) {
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
                    self.engine.character(byte, false)
                } else {
                    self.engine.punctuation(byte)
                }
            }
            "command" => {
                let Some(command) = request["name"].as_str().and_then(Command::from_name) else {
                    return json!({"error":"invalid_command"});
                };
                if command == Command::CommitCandidate && !self.display_candidates().is_empty() {
                    self.select_display(0)
                } else {
                    self.engine.command(command)
                }
            }
            "caret" => {
                let snapshot = self.engine.snapshot();
                let Some(position) = request["position"]
                    .as_u64()
                    .and_then(|offset| usize::try_from(offset).ok())
                    .filter(|&offset| snapshot.editing_text.is_char_boundary(offset))
                else {
                    return json!({"error":"invalid_caret"});
                };
                if self.nine_key {
                    return json!({"error":"invalid_caret"});
                }
                self.engine.set_caret(Some(position));
                KeyResult::handled()
            }
            "select" => {
                if request["generation"].as_u64() != Some(self.generation) {
                    return json!({"error":"stale_generation"});
                }
                let Some(index) = request["index"]
                    .as_u64()
                    .and_then(|n| usize::try_from(n).ok())
                else {
                    return json!({"error":"invalid_candidate"});
                };
                if index >= self.display_candidates().len() {
                    return json!({"error":"invalid_candidate"});
                }
                self.select_display(index)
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
                let Ok(personal) = store.records(false) else {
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
                let Ok(personal) = store.records(false) else {
                    return json!({"error":"personal_store_failed"});
                };
                self.personal = personal;
                KeyResult::handled()
            }
            "personal_query" => return self.query_personal(request),
            "personal_commit" => match self.commit_personal(request) {
                Ok(result) => result,
                Err(error) => return json!({"error":error}),
            },
            "personal_action" => match self.act_personal(request) {
                Ok(result) => result,
                Err(error) => return json!({"error":error}),
            },
            "personal_list" => return json!({"records":self.personal}),
            "reset" => self.engine.command(Command::Cancel),
            "view" => return self.view(KeyResult::handled()),
            _ => return json!({"error":"unknown_operation"}),
        };
        #[cfg(target_os = "windows")]
        if let Some(candidates) = &mut self.windows_candidates {
            if !self.nine_key {
                candidates.update(&self.engine.snapshot());
            }
        }
        self.generation += 1;
        self.view(result)
    }

    // 自定义条目只在整段编码精确匹配时覆盖；其余拼音解码继续走原引擎。
    fn display_candidates(&self) -> Vec<(String, Option<usize>)> {
        self.project_candidates(&self.engine.snapshot())
    }

    fn project_candidates(
        &self,
        snapshot: &msime_engine::SessionSnapshot,
    ) -> Vec<(String, Option<usize>)> {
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
        for record in &self.personal {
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
        #[cfg(target_os = "windows")]
        if !self.nine_key {
            if let Some(candidates) = &self.windows_candidates {
                windows_candidates::retain_sentence_tails(snapshot, &mut rows);
                if !candidates.options.mixed {
                    rows.retain(|row| {
                        row.1.is_none_or(|index| {
                            !windows_candidates::uses_initials(&snapshot.candidates[index])
                        })
                    });
                }
                for (text, position) in &candidates.suggestions {
                    let row = rows
                        .iter()
                        .find(|row| &row.0 == text)
                        .cloned()
                        .filter(|row| {
                            row.1.is_some_and(|i| {
                                snapshot.candidate_answers_key.get(i) == Some(&true)
                            })
                        })
                        .unwrap_or_else(|| (text.clone(), None));
                    rows.retain(|row| &row.0 != text);
                    rows.insert((*position).min(rows.len()), row);
                }
            }
        }
        rows.truncate(40);
        rows
    }
    fn select_display(&mut self, index: usize) -> KeyResult {
        match self.display_candidates().get(index).cloned() {
            Some((_, Some(engine_index))) => self.engine.select(engine_index),
            Some((text, None)) => {
                self.engine.command(Command::Cancel);
                KeyResult::committed(text)
            }
            None => KeyResult::unhandled(),
        }
    }

    fn view(&self, result: KeyResult) -> Value {
        let snapshot = self.engine.snapshot();
        let candidates = self.project_candidates(&snapshot);
        let value = json!({
            "generation": self.generation,
            "handled": result.handled,
            "commit": result.commit,
            "preedit": snapshot.preedit,
            "caret": snapshot.caret_position,
            "candidates": candidates.iter().map(|row| &row.0).collect::<Vec<_>>(),
            "code": snapshot.editing_text,
            "private": self.private,
            "layout": if self.nine_key {"nine_key"} else {"qwerty"},
            "spellings": snapshot.nine_key_spellings,
            "reading": snapshot.nine_key_reading
        });
        #[cfg(target_os = "windows")]
        if self.private && !self.nine_key {
            let mut value = value;
            // Mark the engine rows before personal projection. A full answer
            // can still be a completion, a correction or a different split.
            let raw = snapshot.editing_text.as_str();
            if let Some(windows) = &self.windows_candidates {
                // This stays inside the host. Only a whole, confirmed choice is
                // allowed to reach the library, never an editor's surrounding text.
                let mut readings = serde_json::Map::new();
                for (text, index) in &candidates {
                    let reading = match *index {
                        Some(i) => {
                            let row = &snapshot.candidates[i];
                            let complete = snapshot.candidate_answers_key.get(i) == Some(&true);
                            let typed = if complete {
                                raw
                            } else {
                                let n = row.pinyin.bytes().filter(|&b| b != b'\'').count();
                                let Some(part) = raw.get(..n) else { continue };
                                if n >= raw.len()
                                    || !row
                                        .canonical_pinyin
                                        .bytes()
                                        .filter(|&b| b != b'\'')
                                        .eq(part.bytes())
                                {
                                    continue;
                                }
                                part
                            };
                            if !complete && text.chars().count() == 1 {
                                windows_candidates::single_piece(row, typed)
                            } else {
                                windows_candidates::reading(row, typed)
                            }
                        }
                        None => windows.joined_reading(text, raw).map(str::to_owned),
                    };
                    if let Some(reading) = reading {
                        readings.insert(text.clone(), Value::String(reading));
                    }
                }
                if !readings.is_empty() {
                    value["readings"] = Value::Object(readings);
                }
                value["mixed"] = json!(windows.options.mixed);
            }
            if (1..=6).contains(&raw.len()) && raw.bytes().all(|b| b.is_ascii_lowercase()) {
                let mut singles = serde_json::Map::new();
                for (text, index) in &candidates {
                    let Some(i) = *index else { continue };
                    let row = &snapshot.candidates[i];
                    let reading = row.canonical_pinyin.as_str();
                    if row.source.is_dictionary()
                        && !row.fuzzy
                        && row.fixed_position == 0
                        && row.corrected_from.is_empty()
                        && snapshot.candidate_answers_key.get(i) == Some(&true)
                        && text.chars().count() == 1
                        && reading.bytes().all(|b| b.is_ascii_lowercase())
                        && (reading == raw || (raw.len() == 1 && reading.starts_with(raw)))
                    {
                        singles.insert(text.clone(), json!(reading));
                    }
                }
                if !singles.is_empty() {
                    value["singles"] = Value::Object(singles);
                }
            }
            // Separate from exact dictionary matches: never credit a whole
            // sentence as a learned occurrence of its last word.
            let tails = candidates
                .iter()
                .take_while(|(_, i)| i.is_some_and(|n| snapshot.candidates[n].sentence_association))
                .count();
            if tails >= 2 {
                value["sentence_count"] = json!(tails);
            }
            let mut reading = None;
            value["exact"] = json!(candidates
                .iter()
                .map(|(_, index)| {
                    let Some(i) = *index else { return false };
                    let row = &snapshot.candidates[i];
                    if !row.source.is_dictionary()
                        || row.fuzzy
                        || row.fixed_position != 0
                        || !row.corrected_from.is_empty()
                        || !row.canonical_pinyin.contains('\'')
                        || snapshot.candidate_answers_key.get(i) != Some(&true)
                        || !row
                            .canonical_pinyin
                            .bytes()
                            .filter(|&c| c != b'\'')
                            .eq(raw.bytes().filter(|&c| c != b'\''))
                    {
                        return false;
                    }
                    *reading.get_or_insert(row.canonical_pinyin.as_str()) == row.canonical_pinyin
                })
                .collect::<Vec<_>>());
            value["complete"] = json!(candidates
                .iter()
                .map(|(_, index)| {
                    index.is_none_or(|index| {
                        snapshot.candidate_answers_key.get(index) == Some(&true)
                    })
                })
                .collect::<Vec<_>>());
            return value;
        }
        value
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
