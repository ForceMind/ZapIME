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

pub(super) struct WindowsCandidates {
    base: SessionOptions,
    pub(super) options: Options,
    probe: Session,
    typed: String,
    suggested_for: String,
    pub(super) suggestions: Vec<(String, usize)>,
}

impl WindowsCandidates {
    pub(super) fn new(base: SessionOptions) -> Result<Self, String> {
        let mut options = base.clone();
        options.sentence_alternatives = false;
        options.autocorrect_types = request_autocorrect_mask(true, true);
        let mut probe = Session::new(options).map_err(|_| "session_open_failed")?;
        probe.set_cloud_candidates_enabled(false);
        Ok(Self {
            base,
            options: Options::default(),
            probe,
            typed: String::new(),
            suggested_for: String::new(),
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
        self.suggested_for.clear();
        self.suggestions.clear();
        if !self.typed.is_empty() {
            self.probe.command(Command::Cancel);
            self.typed.clear();
        }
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
        self.suggested_for.clear();
        self.suggestions.clear();
        if let Some(item) = self.suggest(view) {
            self.suggested_for.push_str(&view.editing_text);
            self.suggestions.push(item);
        }
        if view.editing_text.is_empty() && !self.typed.is_empty() {
            self.probe.command(Command::Cancel);
            self.typed.clear();
        }
    }

    fn query(&mut self, input: &str) -> SessionSnapshot {
        if !input.starts_with(&self.typed) {
            self.probe.command(Command::Cancel);
            self.typed.clear();
        }
        for key in input.bytes().skip(self.typed.len()) {
            self.probe.character(key, false);
        }
        self.typed.clear();
        self.typed.push_str(input);
        self.probe.snapshot()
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

        // Reuse the best grounded prefix. Try one suffix only, so a mostly
        // abbreviated spelling cannot trigger a search over all segmentations.
        if let Some(prefix) = first.filter(|row| {
            self.options.mixed
                && !full
                && pinyin_word(row)
                && row.corrected_from.is_empty()
                && row
                    .pinyin
                    .split('\'')
                    .next()
                    .is_some_and(|first| first.len() >= 2)
                && row.word.chars().count() >= 2
        }) {
            let consumed = prefix.pinyin.bytes().filter(|&b| b != b'\'').count();
            if let Some(suffix) = raw.get(consumed..).filter(|s| {
                (2..=MAX_SUFFIX_KEYS).contains(&s.len())
                    && consumed > 0
                    && spelling_eq(&prefix.pinyin, &raw[..consumed])
            }) {
                let correction = self.options.correction;
                let result = self.query(suffix);
                let tail = complete_rows(&result)
                    .find(|row| correction || row.corrected_from.is_empty())
                    .filter(|row| row.word.chars().nth(1).is_some());
                if let Some(tail) = tail {
                    return Some((format!("{}{}", prefix.word, tail.word), 0));
                }
            }
        }

        if !self.options.correction {
            return None;
        }
        let mixed = self.options.mixed;
        let result = self.query(raw);
        let corrected = complete_rows(&result)
            .find(|row| row.corrected_from == raw && (mixed || !uses_initials(row)))?;
        Some((corrected.word.clone(), 0))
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
