// Game voice lines in captions. "They speak" hears all the sound of the game or the
// voice chat, so the game's own announcer ("Spike planted", "Last enemy standing",
// "Double kill") was captioned and translated like a person. A finished line made of
// such lines (and at most one other word) is left out; so are the live words while
// they are only that. A teammate's longer sentence that has one in it ("spike planted
// B, rotate") is kept.
//
// Matching is loose, so Whisper's small slips still match ("spike plan it",
// "30 seconds remain"): each line from the lists is compared with the same number of
// words in the caption, letter by letter, and counts at 75 to 80 % alike or more
// (short words like "ace" only when exactly the same).

/// Lines that games say often, in English (most announcers speak English whatever
/// the language of the game). Lower case, letters and digits only.
const BUILT_IN: &[&str] = &[
    // Valorant
    "spike planted", "spike defused", "spike detonated", "the spike has been planted", "the spike has been defused",
    "last enemy standing", "last one standing", "last player standing", "one enemy remaining", "one enemy left",
    "two enemies remaining", "three enemies remaining", "enemy remaining", "enemies remaining",
    "round won", "round lost", "round win", "round loss", "match point", "team match point", "overtime", "sudden death",
    "buy phase", "buy phase ending", "last round before switching sides", "switching sides", "last round of the half",
    "30 seconds remain", "thirty seconds remain", "10 seconds remain", "ten seconds remain", "one minute remains",
    "clutch", "flawless", "thrifty", "ace", "team ace", "victory", "defeat", "draw",
    // Counter-Strike
    "terrorists win", "counter terrorists win", "counter terrorist win", "bomb has been planted", "the bomb has been planted",
    "bomb has been defused", "the bomb has been defused", "round draw", "hostage has been rescued", "all hostages have been rescued",
    "target bombed", "target saved",
    // League of Legends, Dota 2
    "welcome to summoners rift", "minions have spawned", "thirty seconds until minions spawn", "first blood",
    "an enemy has been slain", "you have been slain", "an ally has been slain", "you have slain an enemy",
    "double kill", "triple kill", "quadra kill", "penta kill", "enemy double kill", "enemy triple kill", "enemy quadra kill", "enemy penta kill",
    "killing spree", "rampage", "unstoppable", "dominating", "godlike", "legendary", "shutdown", "enemy shutdown",
    "your team has destroyed a turret", "your turret has been destroyed", "your team has destroyed an inhibitor",
    "your inhibitor has been destroyed", "inhibitor is respawning", "ace", "monster kill", "ultra kill", "mega kill", "wicked sick", "holy shit",
    // Overwatch
    "objective captured", "we have taken the objective", "the enemy has taken the objective", "the enemy is capturing the objective",
    "we are capturing the objective", "prepare to attack", "prepare to defend", "defend the objective", "attack the objective",
    "the payload is moving", "push the payload", "stop the payload", "round two", "round three", "final round",
    // PUBG, Fortnite, Apex Legends
    "winner winner chicken dinner", "restricting the play area", "the play area will be restricted", "the play zone will begin to shrink",
    "victory royale", "the storm eye is shrinking", "the storm is forming", "the ring is closing", "ring closing",
    "you are the champion", "you are the champions", "champion squad", "kill leader", "you are the kill leader", "the kill leader has been eliminated",
    // Call of Duty
    "uav online", "enemy uav spotted", "enemy uav overhead", "counter uav online", "we have taken the lead", "we have lost the lead",
    "weve taken the lead", "weve lost the lead", "mission failed", "mission accomplished", "one minute remaining", "thirty seconds remaining",
    "enemy airstrike inbound", "airstrike inbound",
];

/// Little words that don't make a line a person's sentence on their own.
const FILLER: &[&str] = &["the", "a", "an", "and", "uh", "um", "oh", "ah", "yeah", "ok", "okay", "is", "has", "been"];

/// Lower case, letters and digits only, one space between words ("Spike, planted!" -> "spike planted").
pub fn normalise(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars().flat_map(|c| c.to_lowercase()) {
        if c.is_alphanumeric() {
            out.push(c);
        } else if c == '\'' || c == '\u{2019}' {
            // "we've" -> "weve"
        } else if !out.ends_with(' ') && !out.is_empty() {
            out.push(' ');
        }
    }
    out.trim().to_string()
}

fn similar(a: &str, b: &str) -> f32 {
    let a: Vec<char> = a.chars().collect();
    let b: Vec<char> = b.chars().collect();
    if a.is_empty() || b.is_empty() {
        return 0.0;
    }
    let mut prev: Vec<usize> = (0..=b.len()).collect();
    let mut cur = vec![0; b.len() + 1];
    for i in 1..=a.len() {
        cur[0] = i;
        for j in 1..=b.len() {
            cur[j] = (prev[j] + 1).min(cur[j - 1] + 1).min(prev[j - 1] + usize::from(a[i - 1] != b[j - 1]));
        }
        std::mem::swap(&mut prev, &mut cur);
    }
    1.0 - prev[b.len()] as f32 / a.len().max(b.len()) as f32
}

/// The user's own lines to leave out: comma separated, at most 40.
pub fn parse_list(raw: &str) -> Vec<String> {
    raw.split([',', ';', '\n']).map(normalise).filter(|p| !p.is_empty()).take(40).collect()
}

/// When the caption is a game's voice line (or the user's own line to skip), the line
/// it matched. `game` turns the built-in list on.
pub fn matches(text: &str, game: bool, own: &[String]) -> Option<String> {
    let line = normalise(text);
    if line.is_empty() {
        return None;
    }
    let words: Vec<&str> = line.split(' ').collect();
    let mut covered = vec![false; words.len()];
    let mut first: Option<String> = None;
    let lists = own.iter().map(|s| s.as_str()).chain(if game { BUILT_IN.iter().copied() } else { [].iter().copied() });
    for phrase in lists {
        let n = phrase.split(' ').count();
        if n == 0 || n > words.len() + 1 {
            continue;
        }
        // the same number of words, and one more or one fewer (Whisper splits and joins words)
        for len in [n, n + 1, n.saturating_sub(1)] {
            if len == 0 || len > words.len() {
                continue;
            }
            for start in 0..=(words.len() - len) {
                if covered[start..start + len].iter().all(|c| *c) {
                    continue;
                }
                let window = words[start..start + len].join(" ");
                // short words ("ace") must match exactly; longer lines may have a slip or two
                let needed = if phrase.len() <= 6 { 0.99 } else if phrase.len() < 12 { 0.8 } else { 0.75 };
                if similar(&window, phrase) >= needed {
                    covered[start..start + len].iter_mut().for_each(|c| *c = true);
                    first.get_or_insert_with(|| phrase.to_string());
                }
            }
        }
    }
    let left = words.iter().zip(&covered).filter(|(w, c)| !**c && !FILLER.contains(w)).count();
    if first.is_some() && left <= 1 { first } else { None }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn game_lines_are_left_out() {
        assert!(matches("Last enemy standing.", true, &[]).is_some());
        assert!(matches("Spike planted!", true, &[]).is_some());
        assert!(matches("Spike plan it", true, &[]).is_some());
        assert!(matches("30 seconds remain.", true, &[]).is_some());
        assert!(matches("Double kill!", true, &[]).is_some());
        assert!(matches("Winner winner chicken dinner!", true, &[]).is_some());
        assert!(matches("Terrorists win.", true, &[]).is_some());
        assert!(matches("Ace!", true, &[]).is_some());
    }

    #[test]
    fn people_are_kept() {
        assert!(matches("Spike planted B, rotate now", true, &[]).is_none());
        assert!(matches("He's on the left, push with me", true, &[]).is_none());
        assert!(matches("I need a heal, I'm one shot", true, &[]).is_none());
        assert!(matches("We lost that round because nobody rotated", true, &[]).is_none());
        assert!(matches("Grace is in the space", true, &[]).is_none());   // "ace" only as a whole word
        assert!(matches("Last enemy standing.", false, &[]).is_none());   // setting off
    }

    #[test]
    fn own_list() {
        let own = parse_list("enemy spotted, Need backup");
        assert!(matches("Enemy spotted!", false, &own).is_some());
        assert!(matches("need back up", false, &own).is_some());
        assert!(matches("enemy spotted near the bridge go left", false, &own).is_none());
    }

    #[test]
    fn wider_check() {
        let people = ["one is low on A, he's one shot", "I'm planting, cover me", "they're stacking B, rotate",
            "nice shot man", "wait for my flash", "can someone buy me a gun", "save this round, we have no money",
            "he's behind the box on the left", "I have no ultimate yet", "push now push now", "good game everyone",
            "where's the last one", "the last one is in heaven", "I think they rotated mid", "drop me a rifle please",
            "who is playing Sage this game", "my mic is too loud", "we need to win this round", "he defused it, sorry",
            "I'll take the long angle", "they planted on B, we need to retake", "careful there's an operator mid",
            "the payload is ours if we push now together", "she has a sniper on the roof", "I lost that duel, he's low",
            "enemy on the stairs, two of them", "let's play for picks this half", "go go go, they're rushing A",
            "does anyone have a smoke left", "the bomb is on the B site near the boxes"];
        let game = ["Last enemy standing!", "Spike planted.", "Spike defused.", "Thirty seconds remain.", "Match point.",
            "Round won.", "Round lost.", "Counter-terrorists win.", "The bomb has been planted.", "First blood!",
            "An enemy has been slain.", "Penta kill!", "Objective captured.", "Prepare to attack.", "Victory Royale!",
            "Restricting the play area.", "We've taken the lead.", "Enemy UAV spotted.", "Switching sides.", "Overtime!",
            "Flawless.", "Team ace!", "One enemy remaining.", "The ring is closing.", "You have been slain."];
        let kept_wrongly: Vec<_> = people.iter().filter(|t| matches(t, true, &[]).is_some()).collect();
        let missed: Vec<_> = game.iter().filter(|t| matches(t, true, &[]).is_none()).collect();
        assert!(kept_wrongly.is_empty(), "people's lines left out: {kept_wrongly:?}");
        assert!(missed.is_empty(), "game lines still shown: {missed:?}");
    }
}
