// SPDX-License-Identifier: GPL-3.0-only
//! Bounded offline fallback for the private Windows Quanpin session.
use msime_engine::{
    request_autocorrect_mask, Command, LocalInputMode, SchemeType, Session, SessionOptions,
    SessionSnapshot, WordItem,
};

const MAX_KEYS: usize = 24;
const MAX_SUFFIX_KEYS: usize = 12;

pub(super) struct WindowsCandidates {
    probe: Session,
    typed: String,
    pub(super) suggestion: Option<(String, usize)>,
}

impl WindowsCandidates {
    pub(super) fn new(mut options: SessionOptions) -> Result<Self, String> {
        options.autocorrect_types = request_autocorrect_mask(true, true);
        let mut probe = Session::new(options).map_err(|_| "session_open_failed")?;
        probe.set_cloud_candidates_enabled(false);
        Ok(Self {
            probe,
            typed: String::new(),
            suggestion: None,
        })
    }

    pub(super) fn update(&mut self, view: &SessionSnapshot) {
        self.suggestion = self.suggest(view);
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

    fn suggest(&mut self, view: &SessionSnapshot) -> Option<(String, usize)> {
        let raw = view.editing_text.as_str();
        if view.scheme != SchemeType::Quanpin
            || view.local_mode != LocalInputMode::None
            || view.dedicated_english
            || !view.conversion.is_empty()
            || view.caret_position != raw.len()
            || !(4..=MAX_KEYS).contains(&raw.len())
            || !raw.bytes().all(|b| b.is_ascii_lowercase())
        {
            return None;
        }
        let first = view.candidates.first();
        let full = view.candidate_answers_key.first() == Some(&true);
        if full && first.is_some_and(|row| spelling_eq(&row.canonical_pinyin, raw)) {
            // A repeated final key can also represent a valid separate syllable.
            // Preserve that interpretation first and offer the shorter one next.
            let last = raw.len() - 1;
            if raw.as_bytes()[last] == raw.as_bytes()[last - 1] {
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
            !full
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
                let result = self.query(suffix);
                let tail = complete_rows(&result)
                    .next()
                    .filter(|row| row.word.chars().nth(1).is_some());
                if let Some(tail) = tail {
                    return Some((format!("{}{}", prefix.word, tail.word), 0));
                }
            }
        }

        let result = self.query(raw);
        let corrected = complete_rows(&result).find(|row| row.corrected_from == raw)?;
        Some((corrected.word.clone(), 0))
    }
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

fn complete_rows(view: &SessionSnapshot) -> impl Iterator<Item = &WordItem> {
    view.candidates
        .iter()
        .zip(&view.candidate_answers_key)
        .filter_map(|(row, &full)| (full && pinyin_word(row)).then_some(row))
}
