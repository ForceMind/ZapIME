// SPDX-License-Identifier: GPL-3.0-only
//! Bounded offline fallback for the private Windows Quanpin session.
use msime_engine::{
    fuzzy_rule, request_autocorrect_mask, Command, FuzzyPinyinOptions, LocalInputMode, SchemeType,
    Session, SessionOptions, SessionSnapshot, WordItem,
};
use serde_json::Value;

const MAX_KEYS: usize = 24;
const MAX_SUFFIX_KEYS: usize = 12;

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) struct Options {
    pub(super) mixed: bool,
    correction: bool,
    fuzzy: u32,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            mixed: true,
            correction: true,
            fuzzy: 0,
        }
    }
}

impl Options {
    pub(super) fn parse(request: &Value) -> Option<Self> {
        let fuzzy = request["fuzzy"].as_u64()?;
        if fuzzy > 0x3f {
            return None;
        }
        Some(Self {
            mixed: request["mixed"].as_bool()?,
            correction: request["correction"].as_bool()?,
            fuzzy: fuzzy as u32,
        })
    }

    fn fuzzy_rules(self) -> u32 {
        [
            fuzzy_rule::Z_ZH,
            fuzzy_rule::C_CH,
            fuzzy_rule::S_SH,
            fuzzy_rule::AN_ANG,
            fuzzy_rule::EN_ENG,
            fuzzy_rule::IN_ING,
        ]
        .into_iter()
        .enumerate()
        .filter_map(|(index, rule)| (self.fuzzy & (1 << index) != 0).then_some(rule))
        .fold(0, |mask, rule| mask | rule)
    }
}

// Keep literal completions separate from the autocorrect lattice: a corrected
// sentence can completely replace a dictionary hit for an unfinished syllable.
struct Probe {
    session: Session,
    typed: String,
}

impl Probe {
    fn new(mut options: SessionOptions, correct: bool) -> Result<Self, String> {
        options.sentence_alternatives = false;
        options.autocorrect_types = if correct {
            request_autocorrect_mask(true, true)
        } else {
            0
        };
        let mut session = Session::new(options).map_err(|_| "session_open_failed")?;
        session.set_cloud_candidates_enabled(false);
        Ok(Self {
            session,
            typed: String::new(),
        })
    }

    fn reset(&mut self) {
        if !self.typed.is_empty() {
            self.session.command(Command::Cancel);
            self.typed.clear();
        }
    }

    fn query(&mut self, input: &str) -> SessionSnapshot {
        if !input.starts_with(&self.typed) {
            self.reset();
        }
        for key in input.bytes().skip(self.typed.len()) {
            self.session.character(key, false);
        }
        self.typed.clear();
        self.typed.push_str(input);
        self.session.snapshot()
    }
}

pub(super) struct WindowsCandidates {
    base: SessionOptions,
    pub(super) options: Options,
    probe: Probe,
    literal: Probe,
    suggested_for: String,
    joined: Option<(String, String)>,
    pub(super) suggestions: Vec<(String, usize)>,
}

impl WindowsCandidates {
    pub(super) fn new(base: SessionOptions) -> Result<Self, String> {
        Ok(Self {
            probe: Probe::new(base.clone(), true)?,
            literal: Probe::new(base.clone(), false)?,
            base,
            options: Options::default(),
            suggested_for: String::new(),
            joined: None,
            suggestions: Vec::new(),
        })
    }

    pub(super) fn configure(
        &mut self,
        engine: &mut Session,
        options: Options,
    ) -> Result<bool, String> {
        if self.options == options {
            return Ok(false);
        }
        if options.fuzzy != self.options.fuzzy {
            let mut session_options = self.base.clone();
            session_options.fuzzy_pinyin = FuzzyPinyinOptions {
                rules: options.fuzzy_rules(),
            };
            // The upstream Session reads fuzzy options at construction. This
            // uses the existing runtime paths and preserves the old session
            // on failure. Callers must apply it with no composition in flight.
            let mut replacement =
                Session::new(session_options).map_err(|_| "session_open_failed")?;
            replacement.set_cloud_candidates_enabled(false);
            *engine = replacement;
        }
        self.options = options;
        self.joined = None;
        self.suggested_for.clear();
        self.suggestions.clear();
        self.probe.reset();
        self.literal.reset();
        Ok(true)
    }

    pub(super) fn update(&mut self, view: &SessionSnapshot) {
        // Moving the caret alone must not drop a whole-spelling correction.
        // Never reuse a row across changed input or a partial conversion.
        if !self.suggestions.is_empty()
            && self.suggested_for == view.editing_text
            && view.conversion.is_empty()
            && view.scheme == SchemeType::Quanpin
            && view.local_mode == LocalInputMode::None
            && !view.dedicated_english
        {
            return;
        }
        self.joined = None;
        self.suggested_for.clear();
        self.suggestions.clear();
        if let Some(item) = self.suggest(view) {
            self.suggested_for.push_str(&view.editing_text);
            self.suggestions.push(item);
        }
        if view.editing_text.is_empty() {
            self.probe.reset();
            self.literal.reset();
        }
    }

    fn query(&mut self, input: &str) -> SessionSnapshot {
        self.probe.query(input)
    }

    // Try at most three distinct cuts, not three homophones at one cut.
    // A longer word can swallow the first syllable of the following word.
    fn join_words(&mut self, view: &SessionSnapshot, raw: &str) -> Option<String> {
        let mut tried = Vec::with_capacity(3);
        let mut fallback = None;
        for prefix in view.candidates.iter().take(40) {
            if !pinyin_word(prefix)
                || !prefix.corrected_from.is_empty()
                || prefix.word.chars().nth(1).is_none()
                || prefix.pinyin.split('\'').next()?.len() < 2
            {
                continue;
            }
            let n = prefix.pinyin.bytes().filter(|&b| b != b'\'').count();
            let Some(tail) = raw.get(n..) else { continue };
            if !(2..=MAX_SUFFIX_KEYS).contains(&tail.len())
                || !spelling_eq(&prefix.pinyin, &raw[..n])
                || tried.contains(&n)
            {
                continue;
            }
            tried.push(n);
            fallback.get_or_insert((prefix, tail));
            let literal = self.literal.query(tail);
            if let Some(word) = complete_rows(&literal)
                .next()
                .filter(|w| w.corrected_from.is_empty() && w.word.chars().nth(1).is_some())
            {
                let text = format!("{}{}", prefix.word, word.word);
                if let (Some(left), Some(right)) = (reading(prefix, &raw[..n]), reading(word, tail))
                {
                    self.joined = Some((text.clone(), format!("{left} {right}")));
                }
                return Some(text);
            }
            if tried.len() == 3 {
                break;
            }
        }
        // A typo is a fallback, never stronger than a literal reading.
        let (prefix, tail) = fallback.filter(|_| self.options.correction)?;
        let corrected = self.query(tail);
        let word = complete_rows(&corrected)
            .next()
            .filter(|w| w.word.chars().nth(1).is_some())?;
        Some(format!("{}{}", prefix.word, word.word))
    }

    pub(super) fn joined_reading(&self, text: &str, raw: &str) -> Option<&str> {
        self.joined
            .as_ref()
            .filter(|(word, _)| word == text && self.suggested_for == raw)
            .map(|(_, reading)| reading.as_str())
    }

    // Initials have many homophones. Keep the dictionary's first row;
    // allow two alternate pairs with common individual readings.
    fn initial_pairs(&mut self, raw: &str) -> Vec<String> {
        let choices = self.query(raw);
        let left = self.query(&raw[..1]);
        let right = self.query(&raw[1..]);
        let common = |view: &SessionSnapshot, c: char| {
            complete_rows(view)
                .filter(|row| row.word.chars().count() == 1)
                .take(8)
                .position(|row| row.word.starts_with(c))
        };
        let mut ranked: Vec<_> = complete_rows(&choices)
            .filter(|row| row.word.chars().count() == 2)
            .take(12)
            .filter_map(|row| {
                let mut chars = row.word.chars();
                let a = common(&left, chars.next()?)?;
                let b = common(&right, chars.next()?)?;
                Some(((a + 1) * (b + 1), row.word.clone()))
            })
            .collect();
        ranked.sort_by_key(|(score, _)| *score);
        ranked.into_iter().map(|(_, word)| word).collect()
    }

    fn initials(&mut self, raw: &str, view: &SessionSnapshot) -> Option<(String, usize)> {
        if raw.len() == 2 {
            for pair in self.initial_pairs(raw).into_iter().take(2) {
                if let Some(index) = view.candidates.iter().position(|row| row.word == pair) {
                    if index >= 5 && view.candidate_answers_key.get(index) == Some(&true) {
                        let slot = 2 + 2 * self.suggestions.len();
                        self.suggestions.push((pair, slot));
                    }
                }
            }
            return None;
        }
        if !(4..=7).contains(&raw.len()) || view.candidate_answers_key.contains(&true) {
            return None;
        }
        // Build one alternative from short dictionary-backed spans instead
        // of enumerating the product of all single-character readings.
        let mut phrase = String::new();
        let mut start = 0;
        while start < raw.len() - 2 {
            let width = if start == 0 && raw.len() % 2 == 1 {
                1
            } else {
                2
            };
            let span = self.query(&raw[start..start + width]);
            let next = complete_rows(&span).find(|r| r.word.chars().count() == width)?;
            phrase.push_str(&next.word);
            start += width;
        }
        phrase.push_str(self.initial_pairs(&raw[start..]).first()?);
        Some((phrase, 1))
    }

    fn suggest(&mut self, view: &SessionSnapshot) -> Option<(String, usize)> {
        let raw = view.editing_text.as_str();
        if view.scheme != SchemeType::Quanpin
            || view.local_mode != LocalInputMode::None
            || view.dedicated_english
            || !view.conversion.is_empty()
            || view.caret_position != raw.len()
            || !(2..=MAX_KEYS).contains(&raw.len())
            || !raw.bytes().all(|b| b.is_ascii_lowercase())
        {
            return None;
        }
        if raw.bytes().all(|c| b"bcdfghjklmnpqrstvwxyz".contains(&c))
            && !matches!(raw, "zh" | "ch" | "sh")
        {
            return if self.options.mixed {
                self.initials(raw, view)
            } else {
                None
            };
        }
        if raw.len() < 4 {
            return None;
        }
        let first = view.candidates.first();
        let full = view.candidate_answers_key.first() == Some(&true);
        if full && first.is_some_and(|row| spelling_eq(&row.canonical_pinyin, raw)) {
            // A repeated final key can also represent a valid separate syllable.
            // Preserve that interpretation first and offer the shorter one next.
            let last = raw.len() - 1;
            if self.options.correction && raw.as_bytes()[last] == raw.as_bytes()[last - 1] {
                let shortened = &raw[..last];
                let result = self.query(shortened);
                return complete_rows(&result)
                    .find(|row| spelling_eq(&row.canonical_pinyin, shortened))
                    .filter(|row| Some(row.word.as_str()) != first.map(|row| row.word.as_str()))
                    .map(|row| (row.word.clone(), 1));
            }
            return None;
        }

        if self.options.mixed && !full {
            if let Some(phrase) = self.join_words(view, raw) {
                return Some((phrase, 0));
            }
        }
        // A verified mixed spelling can consume every key even when the
        // canonical spelling is longer. A correction must not drop an onset
        // (zen'm'y -> zen'y) ahead of that literal dictionary answer.
        let keep_first = full
            && first.is_some_and(|row| {
                row.source.is_dictionary()
                    && row.corrected_from.is_empty()
                    && !row.fuzzy
                    && ((!uses_initials(row)
                        && row.canonical_pinyin.replace('\'', "").starts_with(raw))
                        || (self.options.mixed && reading(row, raw).is_some()))
            });

        if !self.options.correction {
            return None;
        }
        let mixed = self.options.mixed;
        let result = self.query(raw);
        let corrected = complete_rows(&result)
            .find(|row| row.corrected_from == raw && (mixed || !uses_initials(row)))?;
        if keep_first && first.is_some_and(|r| r.word == corrected.word) {
            return None;
        }
        Some((corrected.word.clone(), usize::from(keep_first)))
    }
}

// Keep the decoder's actual source indices. Extra lattice readings must
// neither displace exact dictionary hits nor flood the partial-selection rows.
pub(super) fn retain_sentence_tails(
    view: &SessionSnapshot,
    rows: &mut Vec<(String, Option<usize>)>,
) {
    let Some(first) = view.candidates.first() else {
        return;
    };
    let tail_prefix = |index: usize| -> Option<&str> {
        let row = &view.candidates[index];
        let tail = row.sentence_words.last()?;
        if !row.sentence_association
            || row.sentence_words.len() < 2
            || tail.chars().count() != 2
            || row.fuzzy
            || row.fixed_position != 0
            || !row.corrected_from.is_empty()
            || view.candidate_answers_key.get(index) != Some(&true)
            || row.canonical_pinyin != first.canonical_pinyin
            || !pinyin_word(row)
        {
            return None;
        }
        row.word.strip_suffix(tail).filter(|s| !s.is_empty())
    };
    let prefix = if view.conversion.is_empty()
        && view.caret_position == view.editing_text.len()
        && first.sentence_association
        && spelling_eq(&first.canonical_pinyin, &view.editing_text)
    {
        tail_prefix(0)
    } else {
        None
    };
    let mut extra = 0;
    rows.retain(|(_, source)| {
        let Some(i) = *source else { return true };
        if i == 0 || !view.candidates[i].sentence_association {
            return true;
        }
        if extra < 2 && prefix.is_some() && tail_prefix(i) == prefix {
            extra += 1;
            return true;
        }
        false
    });
}

// Only a literal, fully typed single can start a new multi-piece word.
pub(super) fn single_piece(row: &WordItem, typed: &str) -> Option<String> {
    (pinyin_word(row)
        && row.word.chars().count() == 1
        && row.source.is_dictionary()
        && !row.fuzzy
        && row.fixed_position == 0
        && row.corrected_from.is_empty()
        && (1..=6).contains(&typed.len())
        && typed.bytes().all(|b| b.is_ascii_lowercase())
        && row.pinyin == typed
        && row.canonical_pinyin == typed)
        .then(|| typed.to_owned())
}

// Only bind a selected word to syllables supplied by the decoder. A corrected
// spelling, fuzzy match or a predictive extra syllable is not such evidence.
pub(super) fn reading(row: &WordItem, raw: &str) -> Option<String> {
    if !pinyin_word(row)
        || row.fuzzy
        || row.fixed_position != 0
        || !row.corrected_from.is_empty()
        || !(row.source.is_dictionary() || row.sentence_association)
        || !spelling_eq(&row.pinyin, raw)
        || row.canonical_pinyin.len() > 128
    {
        return None;
    }
    let syllables = row.canonical_pinyin.split('\'');
    let n = syllables.clone().count();
    if n < 2 || n != row.word.chars().count() || n != row.pinyin.split('\'').count() {
        return None;
    }
    for (index, (typed, full)) in row.pinyin.split('\'').zip(syllables).enumerate() {
        if typed.is_empty()
            || full.len() > 6
            || !full.bytes().all(|b| b.is_ascii_lowercase())
            || !full.starts_with(typed)
            || (typed != full
                && index + 1 != n
                && typed.len() != 1
                && !matches!(typed, "zh" | "ch" | "sh"))
        {
            return None;
        }
    }
    Some(row.canonical_pinyin.replace('\'', " "))
}

fn spelling_eq(spelling: &str, raw: &str) -> bool {
    spelling.bytes().filter(|&b| b != b'\'').eq(raw.bytes())
}

fn pinyin_word(row: &WordItem) -> bool {
    (row.source.is_dictionary() || row.source.is_generated_or_fallback())
        && !row.word.is_empty()
        && row.word.chars().all(|c| {
            matches!(c, '\u{3400}'..='\u{4dbf}' | '\u{4e00}'..='\u{9fff}' | '\u{20000}'..='\u{323af}')
        })
}

// Dictionary rows store the matched syllables and the canonical reading
// separately. An onset replacing a whole syllable represents an abbreviated
// match. Keep a standalone prefix and ordinary last-syllable completion.
pub(super) fn uses_initials(row: &WordItem) -> bool {
    if !pinyin_word(row)
        || row.fuzzy
        || (!row.pinyin.contains('\'') && row.word.chars().count() == 1)
    {
        return false;
    }
    row.pinyin
        .split('\'')
        .zip(row.canonical_pinyin.split('\''))
        .any(|(typed, full)| {
            let onset = (typed.len() == 1
                && b"bcdfghjklmnpqrstvwxyz".contains(&typed.as_bytes()[0]))
                || matches!(typed, "zh" | "ch" | "sh");
            onset && full.len() > typed.len() && full.starts_with(typed)
        })
}

fn complete_rows(view: &SessionSnapshot) -> impl Iterator<Item = &WordItem> {
    view.candidates
        .iter()
        .zip(&view.candidate_answers_key)
        .filter_map(|(row, &full)| (full && pinyin_word(row)).then_some(row))
}

#[cfg(test)]
mod tests {
    use super::*;
    use msime_engine::CandidateSource;
    use serde_json::json;

    #[test]
    fn validates_options_and_maps_only_selected_fuzzy_rules() {
        for (bit, expected) in [
            fuzzy_rule::Z_ZH,
            fuzzy_rule::C_CH,
            fuzzy_rule::S_SH,
            fuzzy_rule::AN_ANG,
            fuzzy_rule::EN_ENG,
            fuzzy_rule::IN_ING,
        ]
        .into_iter()
        .enumerate()
        {
            let options =
                Options::parse(&json!({"mixed": false, "correction": true, "fuzzy": 1 << bit}))
                    .unwrap();
            assert!(!options.mixed && options.correction);
            assert_eq!(options.fuzzy_rules(), expected);
        }
        for invalid in [
            json!({"mixed":true,"correction":true,"fuzzy":64}),
            json!({"mixed":true,"correction":true,"fuzzy":-1}),
            json!({"mixed":true,"correction":true,"fuzzy":0.5}),
            json!({"mixed":true,"fuzzy":0}),
        ] {
            assert!(Options::parse(&invalid).is_none());
        }
    }

    #[test]
    fn word_memory_requires_verified_syllables() {
        let mut single = WordItem::new("chong", "重", 1, CandidateSource::Database, "chong");
        assert_eq!(single_piece(&single, "chong").as_deref(), Some("chong"));
        assert_eq!(single_piece(&single, "zhong"), None);
        assert_eq!(single_piece(&single, "ch"), None);
        single.fuzzy = true;
        assert_eq!(single_piece(&single, "chong"), None);
        single.fuzzy = false;
        single.corrected_from = "chogn".into();
        assert_eq!(single_piece(&single, "chong"), None);
        let mut word = WordItem::new("ban'b", "半边", 1, CandidateSource::Database, "ban'bian");
        assert_eq!(reading(&word, "banb").as_deref(), Some("ban bian"));
        assert_eq!(reading(&word, "banx"), None);
        word.fuzzy = true;
        assert_eq!(reading(&word, "banb"), None);
        word.fuzzy = false;
        word.corrected_from = "babn".into();
        assert_eq!(reading(&word, "banb"), None);
        let extra = WordItem::new(
            "ni'hao",
            "你好吗",
            1,
            CandidateSource::Database,
            "ni'hao'ma",
        );
        assert_eq!(reading(&extra, "nihao"), None);
    }

    #[test]
    fn full_spelling_keeps_partial_candidates_and_incomplete_final_syllables() {
        for (typed, reading, text, expected) in [
            ("n'h", "ni'hao", "你好", true),
            ("n'hao", "ni'hao", "你好", true),
            ("ni'h", "ni'hao", "你好", true),
            ("ni'ha", "ni'hao", "你好", false),
            ("ni'hao", "ni'hao", "你好", false),
            ("ni'hao", "ni'hao'ma", "你好吗", false),
            ("n", "ni", "你", false),
            ("ni", "ni", "你", false),
            ("a", "a", "啊", false),
        ] {
            let row = WordItem::new(typed, text, 1, CandidateSource::Database, reading);
            assert_eq!(uses_initials(&row), expected, "{typed} -> {reading}");
        }
    }
}
