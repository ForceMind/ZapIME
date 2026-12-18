// SPDX-License-Identifier: GPL-3.0-only
//! Local Windows homophone ranking on the dedicated ranking worker.
//! Only verified immutable weights are cached. Each neural scorer is request-local.

use msime_engine::ordering::{Reranker, SentenceModel};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::cell::RefCell;
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::Arc;

const CONTEXT_LIMIT: usize = 32;
const WORD_LIMIT: usize = 8;
const SENTENCE_START: &str = "\u{1}";
const HEADER_BYTES: usize = 16;
const ENTRY_BYTES: usize = 12;

// These descriptors are pinned by the vendored editions/pinyin.lock.json and
// neural-model.lock.json. Verify the bytes that are actually parsed, never a
// separate earlier read or a manifest supplied by an installed package.
struct Asset {
    name: &'static str,
    size: usize,
    sha256: &'static str,
}

const BIGRAM: Asset = Asset {
    name: "msime-bigram.bin",
    size: 12_000_016,
    sha256: "79607ae9fcd80ef6df2f001cfbc1fa6048f81c1de00f45c634bbc8e132642d88",
};
const TRIGRAM: Asset = Asset {
    name: "msime-trigram.bin",
    size: 12_000_016,
    sha256: "59e4eeba6f3e96cc46f3ae1477e9268187bb9df346634564e989889b282d68ea",
};
const KEYBOARD: Asset = Asset {
    name: "sentence-model.safetensors",
    size: 4_486_280,
    sha256: "86ac529510cb3b4968a5e6ade83ec8080f5b34a0a681e75c362accbbd387d1c1",
};
const DESKTOP: Asset = Asset {
    name: "sentence-model-desktop.safetensors",
    size: 25_480_184,
    sha256: "0a6ecba69bf1d39c7eb49549c716477dd6c03fdf05757773e1f50435262fb469",
};

fn verified_bytes(directory: &Path, asset: &Asset) -> Option<Vec<u8>> {
    let path = directory.join(asset.name);
    if !path.symlink_metadata().ok()?.is_file() {
        return None;
    }
    let file = File::open(path).ok()?;
    if file.metadata().ok()?.len() != asset.size as u64 {
        return None;
    }
    let mut bytes = Vec::with_capacity(asset.size);
    file.take(asset.size as u64 + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    use std::fmt::Write;
    let mut hash = String::with_capacity(64);
    for byte in Sha256::digest(&bytes) {
        write!(&mut hash, "{byte:02x}").ok()?;
    }
    if bytes.len() != asset.size || hash != asset.sha256 {
        return None;
    }
    Some(bytes)
}

// MSNG v1: sorted little-endian u64 keys followed by little-endian f32 log
// ratios. See vendor/msime/crates/engine/src/lattice/ngram.rs. A bounded copy of
// the verified bytes avoids mappings and any mutable-file lifetime assumption.
struct NgramTable {
    bytes: Vec<u8>,
    count: usize,
}

impl NgramTable {
    fn parse(bytes: Vec<u8>) -> Option<Self> {
        if bytes.len() < HEADER_BYTES || &bytes[..8] != b"MSNG\x01\0\0\0" {
            return None;
        }
        let count = u32::from_le_bytes(bytes[8..12].try_into().ok()?) as usize;
        if count == 0 || HEADER_BYTES.checked_add(count.checked_mul(ENTRY_BYTES)?)? != bytes.len() {
            return None;
        }
        let table = Self { bytes, count };
        let mut previous = 0;
        for index in 0..count {
            let key = table.key(index);
            if (index > 0 && key < previous) || !table.value(index).is_finite() {
                return None;
            }
            previous = key;
        }
        Some(table)
    }

    fn key(&self, index: usize) -> u64 {
        let offset = HEADER_BYTES + index * 8;
        u64::from_le_bytes(self.bytes[offset..offset + 8].try_into().unwrap())
    }

    fn value(&self, index: usize) -> f32 {
        let offset = HEADER_BYTES + self.count * 8 + index * 4;
        f32::from_le_bytes(self.bytes[offset..offset + 4].try_into().unwrap())
    }

    fn lookup(&self, words: &[&str]) -> Option<f64> {
        let key = fnv_words(words);
        // A lower-bound binary search matches the upstream duplicate-key rule.
        let mut low = 0;
        let mut high = self.count;
        while low < high {
            let middle = low + (high - low) / 2;
            if self.key(middle) < key {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        (low < self.count && self.key(low) == key).then(|| f64::from(self.value(low)))
    }
}

fn fnv_words(words: &[&str]) -> u64 {
    const PRIME: u64 = 0x0100_0000_01B3;
    let mut state = 0xCBF2_9CE4_8422_2325u64;
    for (index, word) in words.iter().enumerate() {
        if index > 0 {
            state = state.wrapping_mul(PRIME);
        }
        for byte in word.bytes() {
            state ^= u64::from(byte);
            state = state.wrapping_mul(PRIME);
        }
    }
    state
}

fn is_han(character: char) -> bool {
    matches!(character as u32, 0x3400..=0x4dbf | 0x4e00..=0x9fff | 0xf900..=0xfaff | 0x20000..=0x2fa1f | 0x30000..=0x323af)
}

#[derive(Default)]
struct Hits {
    bigram: usize,
    trigram: usize,
}

fn observed_score(table: &NgramTable, words: &[&str], hits: &mut usize) -> f64 {
    table.lookup(words).map_or(0.0, |value| {
        *hits += 1;
        value
    })
}

fn strongest_score(current: f64, other: f64) -> f64 {
    if other.abs() > current.abs() {
        other
    } else {
        current
    }
}

fn context_score(
    bigram: &NgramTable,
    trigram: &NgramTable,
    context: &str,
    word: &str,
    hits: &mut Hits,
) -> f64 {
    if context.is_empty() {
        return observed_score(bigram, &[SENTENCE_START, word], &mut hits.bigram)
            + observed_score(
                trigram,
                &[SENTENCE_START, SENTENCE_START, word],
                &mut hits.trigram,
            );
    }
    // The host provides text, with no word-boundary metadata. Probe plausible
    // adjacent Han word spans up to eight characters. Retain the strongest
    // signed evidence for a consistent word boundary, never sum unrelated
    // overlapping spans. A miss in a sparse MSNG table has zero correction.
    let tail: Vec<_> = context
        .char_indices()
        .rev()
        .take_while(|(_, character)| is_han(*character))
        .map(|(offset, _)| offset)
        .take(WORD_LIMIT * 2)
        .collect();
    let mut best = 0.0;
    for (split, &start) in tail.iter().take(WORD_LIMIT).enumerate() {
        let previous = &context[start..];
        let pair = observed_score(bigram, &[previous, word], &mut hits.bigram);
        let mut triple = if start == 0 {
            observed_score(
                trigram,
                &[SENTENCE_START, previous, word],
                &mut hits.trigram,
            )
        } else {
            0.0
        };
        for &before in tail.iter().skip(split + 1).take(WORD_LIMIT) {
            let score = observed_score(
                trigram,
                &[&context[before..start], previous, word],
                &mut hits.trigram,
            );
            triple = strongest_score(triple, score);
        }
        best = strongest_score(best, pair + triple);
    }
    best
}

fn model(directory: &Path, asset: &Asset) -> Option<Arc<SentenceModel>> {
    SentenceModel::load(&verified_bytes(directory, asset)?)
        .ok()
        .map(Arc::new)
}

// The verified desktop model ties its input and output embeddings. Cosine
// similarity ignores the per-row quantization scale. Keep just the i8 rows,
// not the file, and never cache vectors derived from an editor.
struct Embeddings {
    ids: std::collections::HashMap<char, usize>,
    width: usize,
    rows: Vec<u8>,
}

impl Embeddings {
    fn parse(bytes: &[u8]) -> Option<Self> {
        let offset = 8 + u64::from_le_bytes(bytes.get(..8)?.try_into().ok()?) as usize;
        let header: Value = serde_json::from_slice(bytes.get(8..offset)?).ok()?;
        let vocab: Vec<String> =
            serde_json::from_str(header["__metadata__"]["vocab"].as_str()?).ok()?;
        let tensor = &header["tok.weight"];
        let width = tensor["shape"][1].as_u64()? as usize;
        let start = tensor["data_offsets"][0].as_u64()? as usize;
        let end = tensor["data_offsets"][1].as_u64()? as usize;
        if tensor["dtype"] != "I8" || width == 0 || end - start != width * vocab.len() {
            return None;
        }
        let ids = vocab
            .iter()
            .enumerate()
            .filter_map(|(i, token)| {
                let mut chars = token.chars();
                let c = chars.next()?;
                chars.next().is_none().then_some((c, i))
            })
            .collect();
        Some(Self {
            ids,
            width,
            rows: bytes.get(offset + start..offset + end)?.to_vec(),
        })
    }

    fn row(&self, c: char) -> Option<&[u8]> {
        let offset = self.ids.get(&c)? * self.width;
        self.rows.get(offset..offset + self.width)
    }

    fn similarity(a: &[u8], b: &[u8]) -> f64 {
        let (mut dot, mut aa, mut bb) = (0, 0, 0);
        for (&x, &y) in a.iter().zip(b) {
            let (x, y) = (i32::from(x as i8), i32::from(y as i8));
            dot += x * y;
            aa += x * x;
            bb += y * y;
        }
        f64::from(dot) / (f64::from(aa) * f64::from(bb)).sqrt().max(1.0)
    }

    // Rare technical words can have a very low unconditional probability.
    // Require two distinct context characters to support the entire word.
    // One repeated character or a single coincidental match is insufficient.
    fn support(&self, context: &str, word: &str) -> f64 {
        let mut best = [0.0_f64; 2];
        for (i, c) in context.char_indices() {
            if context[..i].contains(c) {
                continue;
            }
            let Some(left) = self.row(c) else { continue };
            let score = word
                .chars()
                .map(|ch| self.row(ch).map_or(0.0, |r| Self::similarity(left, r)))
                .fold(1.0_f64, f64::min);
            if score > best[1] {
                best[1] = score;
                if best[1] > best[0] {
                    best.swap(0, 1);
                }
            }
        }
        (best[1] - 0.35).clamp(0., 0.25) * 18.
    }
}

struct Resources {
    path: PathBuf,
    bigram: Option<NgramTable>,
    trigram: Option<NgramTable>,
    keyboard: Option<Arc<SentenceModel>>,
    keyboard_tokens: Vec<(char, usize)>,
    // The outer Option remembers whether initialization has been attempted.
    desktop: Option<Option<Arc<SentenceModel>>>,
    embeddings: Option<Embeddings>,
}

impl Resources {
    fn new(path: PathBuf) -> Self {
        let bigram = verified_bytes(&path, &BIGRAM).and_then(NgramTable::parse);
        let trigram = verified_bytes(&path, &TRIGRAM).and_then(NgramTable::parse);
        let keyboard = model(&path, &KEYBOARD);
        Self {
            path,
            bigram,
            trigram,
            keyboard,
            keyboard_tokens: Vec::new(),
            desktop: None,
            embeddings: None,
        }
    }

    // One forward pass before the next key, independent of the spelling.
    // Only retain the immutable vocabulary mapping, never a prefix or scores.
    fn predict(&mut self, context: &str) -> Option<Value> {
        let model = self.keyboard.as_ref()?;
        if self.keyboard_tokens.is_empty() {
            self.keyboard_tokens = ('\u{3400}'..='\u{9fff}')
                .filter_map(|c| Some((c, model.token(c)? as usize)))
                .collect();
        }
        let scores = model.next_log_probabilities(context);
        let mut likely: Vec<_> = self
            .keyboard_tokens
            .iter()
            .filter_map(|&(c, i)| {
                let score = *scores.get(i)?;
                score.is_finite().then_some((c, score))
            })
            .collect();
        if likely.len() > 128 {
            likely.select_nth_unstable_by(128, |a, b| b.1.total_cmp(&a.1));
            likely.truncate(128);
        }
        Some(json!(likely))
    }

    fn prepare_desktop(&mut self) {
        if self.desktop.is_none() {
            self.desktop = Some(verified_bytes(&self.path, &DESKTOP).and_then(|bytes| {
                self.embeddings = Embeddings::parse(&bytes);
                SentenceModel::load(&bytes).ok().map(Arc::new)
            }));
        }
    }
}

thread_local! {
    static RESOURCES: RefCell<Option<Resources>> = const { RefCell::new(None) };
}

// Unlike the upstream per-session reranker, no prefix/token cache survives a
// request or contains text from a previous editor or sensitive input scope.
fn neural_scores(model: &Arc<SentenceModel>, context: &str, words: &[&str]) -> Option<Vec<f32>> {
    let scores = Reranker::new(model.clone()).log_probabilities(context, words);
    (scores.len() == words.len() && scores.iter().all(|score| score.is_finite())).then_some(scores)
}

fn best_index(scores: &[f64], has_context: bool) -> usize {
    let mut best = 0;
    for index in 1..scores.len() {
        if scores[index] > scores[best] {
            best = index;
        }
    }
    // These margins retain the original dictionary order on near-ties. With
    // no preceding text, demand more evidence to override the original order.
    let margin = if has_context { 0.1 } else { 0.45 };
    if scores[best] > scores[0] + margin {
        best
    } else {
        0
    }
}

#[derive(Default)]
struct Report {
    pick: usize,
    ready: bool,
    scored: bool,
    keyboard: bool,
    desktop: bool,
    bigram: bool,
    trigram: bool,
    hits: Hits,
}

impl Report {
    fn json(&self) -> Value {
        json!({
            "pick": self.pick,
            "ready": self.ready,
            "scored": self.scored,
            "keyboard": self.keyboard,
            "desktop": self.desktop,
            "bigram": self.bigram,
            "trigram": self.trigram,
            "bigram_hits": self.hits.bigram,
            "trigram_hits": self.hits.trigram,
        })
    }
}

pub(super) fn request(request: &Value) -> Value {
    let mut report = Report::default();
    let Some(directory) = request["resources"].as_str().map(PathBuf::from) else {
        return report.json();
    };
    let Some(context) = request["context"].as_str() else {
        return report.json();
    };
    let Some(words) = request["words"].as_array() else {
        return report.json();
    };
    let predict = request["stage"] == "predict";
    let desktop = match request["stage"].as_str() {
        Some("predict")
            if words.is_empty() && !context.is_empty() && context.chars().all(is_han) =>
        {
            false
        }
        Some("keyboard") => false,
        Some("desktop") => true,
        _ => return report.json(),
    };
    if !directory.is_absolute()
        || context.chars().count() > CONTEXT_LIMIT
        || context.chars().any(char::is_control)
        || words.len() > WORD_LIMIT
    {
        return report.json();
    }
    let Some(words) = words.iter().map(Value::as_str).collect::<Option<Vec<_>>>() else {
        return report.json();
    };
    let length = words.first().map_or(0, |word| word.chars().count());
    // An empty array is an explicit request to warm the selected resources.
    if !words.is_empty()
        && (words.len() < 2
            || !(1..=WORD_LIMIT).contains(&length)
            || (length == 1 && context.is_empty())
            || words
                .iter()
                .any(|word| word.chars().count() != length || !word.chars().all(is_han)))
    {
        return report.json();
    }
    let mut prediction = None;
    RESOURCES.with(|cell| {
        let mut cache = cell.borrow_mut();
        if cache
            .as_ref()
            .is_none_or(|resources| resources.path != directory)
        {
            *cache = Some(Resources::new(directory));
        }
        let resources = cache.as_mut().unwrap();
        if predict {
            prediction = resources.predict(context);
            return;
        }
        if desktop {
            resources.prepare_desktop();
        }
        report.bigram = resources.bigram.is_some();
        report.trigram = resources.trigram.is_some();
        report.keyboard = resources.keyboard.is_some();
        let desktop_model = resources.desktop.as_ref().and_then(Option::as_ref);
        report.desktop = desktop && desktop_model.is_some();
        let (Some(bigram), Some(trigram), Some(keyboard)) =
            (&resources.bigram, &resources.trigram, &resources.keyboard)
        else {
            return;
        };
        report.ready = !desktop || report.desktop;
        if words.is_empty() || !report.ready {
            return;
        }
        let Some(keyboard_scores) = neural_scores(keyboard, context, &words) else {
            return;
        };
        let desktop_scores = if desktop {
            let Some(scores) =
                desktop_model.and_then(|model| neural_scores(model, context, &words))
            else {
                return;
            };
            Some(scores)
        } else {
            None
        };
        let mut scores = Vec::with_capacity(words.len());
        // Discount part of the unconditional language prior when there is
        // context. Only the small keyboard scorer needs a second pass.
        let prior = if context.is_empty() || length == 1 {
            None
        } else {
            neural_scores(keyboard, "", &words)
        };
        for (index, word) in words.iter().enumerate() {
            let keyboard_score = f64::from(keyboard_scores[index]);
            let neural = desktop_scores.as_ref().map_or(keyboard_score, |scores| {
                (keyboard_score + f64::from(scores[index])) * 0.5
            });
            // Neural scores are mean log probabilities per character. MSNG
            // corrections are per word log ratios; normalize before mixing.
            // The ratio is an auxiliary signal, because the neural score
            // already models the preceding text.
            let ratio = context_score(bigram, trigram, context, word, &mut report.hits);
            let discount = prior.as_ref().map_or(0., |p| 0.5 * f64::from(p[index]));
            let support = if desktop {
                resources
                    .embeddings
                    .as_ref()
                    .map_or(0., |e| e.support(context, word))
            } else {
                0.
            };
            scores.push(neural - discount + support + 0.5 * ratio / length as f64);
        }
        report.pick = best_index(&scores, !context.is_empty());
        report.scored = true;
    });
    if let Some(scores) = prediction {
        return json!({"prediction": scores});
    }
    report.json()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture(entries: &[(&[&str], f32)]) -> Vec<u8> {
        let mut entries: Vec<_> = entries
            .iter()
            .map(|(words, score)| (fnv_words(words), score))
            .collect();
        entries.sort_by_key(|(key, _)| *key);
        let mut bytes = b"MSNG\x01\0\0\0".to_vec();
        bytes.extend_from_slice(&(entries.len() as u32).to_le_bytes());
        bytes.extend_from_slice(&[0; 4]);
        for (key, _) in &entries {
            bytes.extend_from_slice(&key.to_le_bytes());
        }
        for (_, value) in entries {
            bytes.extend_from_slice(&value.to_le_bytes());
        }
        bytes
    }

    #[test]
    fn signed_context_evidence_uses_both_tables() {
        let bigram = NgramTable::parse(fixture(&[
            (&["学习", "数学"], 1.0),
            (&["学习", "默写"], -1.0),
        ]))
        .unwrap();
        let trigram = NgramTable::parse(fixture(&[
            (&["小明", "学习", "数学"], 2.0),
            (&["小明", "学习", "默写"], -2.0),
            (&["越界", "学习", "默写"], 3.0),
        ]))
        .unwrap();
        let mut hits = Hits::default();
        assert_eq!(
            context_score(&bigram, &trigram, "小明学习", "数学", &mut hits),
            3.0
        );
        assert_eq!(
            context_score(&bigram, &trigram, "小明学习", "默写", &mut hits),
            -3.0
        );
        assert_eq!(
            context_score(&bigram, &trigram, "越界。学习", "默写", &mut hits),
            -1.0
        );
        assert_eq!(
            context_score(&bigram, &trigram, "小明学习", "历史", &mut hits),
            0.0
        );
        assert_eq!((hits.bigram, hits.trigram), (3, 2));
    }

    #[test]
    fn rejects_bad_tables_and_unverified_assets() {
        let valid = fixture(&[(&["学习", "数学"], 1.0)]);
        let mut truncated = valid.clone();
        truncated.pop();
        assert!(NgramTable::parse(truncated).is_none());
        let mut invalid_header = valid.clone();
        invalid_header[4] = 2;
        assert!(NgramTable::parse(invalid_header).is_none());
        let invalid_value = fixture(&[(&["学习", "数学"], f32::NAN)]);
        assert!(NgramTable::parse(invalid_value).is_none());
        let directory = tempfile::tempdir().unwrap();
        let asset = Asset {
            name: "test.bin",
            size: 3,
            sha256: "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        };
        let path = directory.path().join(asset.name);
        assert!(verified_bytes(directory.path(), &asset).is_none());
        std::fs::write(&path, b"abc").unwrap();
        assert_eq!(verified_bytes(directory.path(), &asset).unwrap(), b"abc");
        std::fs::write(&path, b"abd").unwrap();
        assert!(verified_bytes(directory.path(), &asset).is_none());
        std::fs::write(&path, b"abcd").unwrap();
        assert!(verified_bytes(directory.path(), &asset).is_none());
    }

    #[test]
    fn scores_keep_ties_and_require_more_evidence_without_context() {
        assert_eq!(best_index(&[-2.0, -2.0, -2.0], true), 0);
        assert_eq!(best_index(&[-2.0, -1.95], true), 0);
        assert_eq!(best_index(&[-2.0, -1.8], true), 1);
        assert_eq!(best_index(&[-2.0, -1.8], false), 0);
        assert_eq!(best_index(&[-2.0, -1.2, -1.2], false), 1);
    }

    #[test]
    fn invalid_requests_and_missing_resources_preserve_order() {
        let directory = tempfile::tempdir().unwrap();
        let resources = directory.path();
        for input in [
            json!({"resources": resources, "context": "天气", "words": [], "stage": "predict"}),
            json!({"resources": resources, "context": "a", "words": [], "stage": "predict"}),
            json!({"resources": resources, "context": "", "words": ["数学", "树"], "stage": "keyboard"}),
            json!({"resources": resources, "context": "", "words": ["数学", "术学"], "stage": "unknown"}),
            json!({"resources": resources, "context": "", "words": ["ab", "aa"], "stage": "keyboard"}),
            json!({"resources": resources, "context": "课程", "words": ["数学", "术学"], "stage": "desktop"}),
            json!({"resources": resources, "context": "", "words": ["数学", "术学"], "stage": "keyboard"}),
        ] {
            let output = request(&input);
            assert_eq!(output["pick"], 0);
            assert_eq!(output["ready"], false);
            assert_eq!(output["scored"], false);
        }
    }

    #[test]
    fn asset_descriptors_match_vendored_locks() {
        let tables: Value = serde_json::from_str(include_str!(
            "../../../vendor/msime/resources/editions/pinyin.lock.json"
        ))
        .unwrap();
        let models: Value = serde_json::from_str(include_str!(
            "../../../vendor/msime/resources/neural-model.lock.json"
        ))
        .unwrap();
        for (asset, lock, label) in [
            (BIGRAM, &tables["artifacts"], "name"),
            (TRIGRAM, &tables["artifacts"], "name"),
            (KEYBOARD, &models["models"], "file"),
            (DESKTOP, &models["models"], "file"),
        ] {
            let entry = lock
                .as_array()
                .unwrap()
                .iter()
                .find(|entry| entry[label] == asset.name)
                .unwrap();
            assert_eq!(entry["size"], asset.size);
            assert_eq!(entry["sha256"], asset.sha256);
        }
    }

    #[test]
    #[ignore = "requires four locked resources in ZAPIME_WINDOWS_RANK_RESOURCES"]
    fn pinned_weights() {
        use std::time::Instant;
        let resources = PathBuf::from(
            std::env::var_os("ZAPIME_WINDOWS_RANK_RESOURCES")
                .expect("ZAPIME_WINDOWS_RANK_RESOURCES must be set"),
        );
        assert!(resources.is_absolute());
        // Fixed synthetic ambiguities. The second context of each pair reverses
        // the first one's meaning while the candidate list stays identical.
        let cases: &[(&str, &[&str], usize)] = &[
            ("依法维护公民的", &["权力", "权利"], 1),
            ("滥用手中的", &["权力", "权利"], 0),
            ("数学课需要记住这个", &["公事", "公式"], 1),
            ("我们今天来是为了谈", &["公事", "公式"], 0),
            ("服务器请求过多需要", &["仙六", "限流", "腺瘤"], 1),
            ("医生诊断患者患有", &["仙六", "限流", "腺瘤"], 2),
        ];
        for stage in ["keyboard", "desktop"] {
            let started = Instant::now();
            let warmed = request(
                &json!({"resources": resources, "context": "", "words": [], "stage": stage}),
            );
            assert_eq!(
                warmed["ready"], true,
                "verified resources required at stage {stage}"
            );
            println!(
                "ranking stage={stage} warm_us={}",
                started.elapsed().as_micros()
            );
            let mut correct = 0;
            let mut bigram_hits = 0;
            let mut trigram_hits = 0;
            for (case, &(context, words, expected)) in cases.iter().enumerate() {
                let started = Instant::now();
                let result = request(
                    &json!({"resources": resources, "context": context, "words": words, "stage": stage}),
                );
                let elapsed = started.elapsed().as_micros();
                assert_eq!(result["scored"], true);
                assert_eq!(result["keyboard"], true);
                assert_eq!(result["desktop"], stage == "desktop");
                let pick = result["pick"].as_u64().unwrap() as usize;
                assert!(pick < words.len());
                correct += usize::from(pick == expected);
                bigram_hits += result["bigram_hits"].as_u64().unwrap();
                trigram_hits += result["trigram_hits"].as_u64().unwrap();
                println!("ranking stage={stage} case={case} pick={pick} expected={expected} elapsed_us={elapsed}");
            }
            println!("ranking stage={stage} correct={correct}/{} bigram_hits={bigram_hits} trigram_hits={trigram_hits}", cases.len());
            // An independent sentence-start trigram probe exercises a known
            // observation in the sparse table, outside the six quality cases.
            let probe = request(
                &json!({"resources": resources, "context":"这个","words":["公事","公式"],"stage":stage}),
            );
            assert!(
                probe["trigram_hits"].as_u64().unwrap() > 0,
                "no actual sentence-start trigram match"
            );
            println!("independent trigram probe hits={}", probe["trigram_hits"]);
            assert!(
                correct >= if stage == "desktop" { cases.len() } else { 4 },
                "synthetic ambiguity regression"
            );
            assert!(bigram_hits > 0, "no actual bigram matches");
        }
    }
}
