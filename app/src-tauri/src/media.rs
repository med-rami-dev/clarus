// "Clarus, next song": play, pause, next and previous for Spotify and any other
// player (a browser, VLC, Windows Media Player...). It uses the media controls
// Windows itself shows over the volume slider, so it needs no Spotify account or
// key, and unlike a media key it picks the player and tells whether it worked.
// Linux has the same thing under the name MPRIS.

use std::time::Duration;

#[derive(Clone, Copy, PartialEq, Debug)]
enum Action { Play, Pause, Next, Previous }

fn action(name: &str) -> Option<Action> {
    Some(match name {
        "play" => Action::Play,
        "pause" => Action::Pause,
        "next" => Action::Next,
        "previous" => Action::Previous,
        _ => return None,
    })
}

/// What is known about one player when choosing which one a command is for.
#[derive(Clone, Copy, Default)]
struct Player { spotify: bool, current: bool, playing: bool, can: bool }

/// The player a command is for. Pause goes only to one that is playing. Next and
/// previous prefer the one you hear, play prefers one that is stopped. After that:
/// the one Windows shows first, then Spotify.
fn choose(what: Action, players: &[Player]) -> Option<usize> {
    let rank = |p: &Player| match what {
        Action::Play => (p.can, !p.playing, p.current, p.spotify),
        _ => (p.playing, p.can, p.current, p.spotify),
    };
    players.iter().enumerate().filter(|(_, p)| what != Action::Pause || p.playing).max_by_key(|(_, p)| rank(p)).map(|(i, _)| i)
}

const NOT_NOW: &str = "The player can't do that right now.";

fn nothing(spotify: bool) -> String {
    if spotify { "Spotify isn't playing right now." } else { "Nothing is playing right now." }.to_string()
}

#[cfg(windows)]
mod win {
    use super::*;
    use windows::Media::Control::{
        GlobalSystemMediaTransportControlsSession as Session, GlobalSystemMediaTransportControlsSessionManager as Manager,
        GlobalSystemMediaTransportControlsSessionPlaybackStatus as Status,
    };

    /// The players open now, whose app ID has `only` in it (all of them when empty).
    fn players(what: Action, only: &str) -> windows::core::Result<Vec<(Session, Player)>> {
        let manager = Manager::RequestAsync()?.join()?;
        let first = manager.GetCurrentSession().and_then(|s| s.SourceAppUserModelId()).map(|s| s.to_string()).unwrap_or_default();
        let mut out = Vec::new();
        for s in manager.GetSessions()? {
            // a player that closes while we look is skipped
            let (Ok(id), Ok(info)) = (s.SourceAppUserModelId(), s.GetPlaybackInfo()) else { continue };
            let id = id.to_string();
            let low = id.to_lowercase();
            if low.contains("org.clarus.app") || !low.contains(only) {
                continue;
            }
            let can = info.Controls().and_then(|c| match what {
                Action::Play => c.IsPlayEnabled(),
                Action::Pause => c.IsPauseEnabled(),
                Action::Next => c.IsNextEnabled(),
                Action::Previous => c.IsPreviousEnabled(),
            });
            let playing = info.PlaybackStatus().map(|p| p == Status::Playing).unwrap_or(false);
            let p = Player { spotify: low.contains("spotify"), current: id == first, playing, can: can.unwrap_or(false) };
            out.push((s, p));
        }
        Ok(out)
    }

    /// Ok(None): no player to do it.
    pub fn press(what: Action, only: &str) -> Result<Option<()>, String> {
        let failed = |e: windows::core::Error| {
            crate::log::write("media", &format!("{what:?}: {e}"));
            NOT_NOW.to_string()
        };
        let list = players(what, only).map_err(failed)?;
        let flags: Vec<Player> = list.iter().map(|(_, p)| *p).collect();
        let Some(i) = choose(what, &flags) else { return Ok(None) };
        let (s, p) = &list[i];
        if what == Action::Play && p.playing {
            return Ok(Some(()));
        }
        let done = match what {
            Action::Play => s.TryPlayAsync(),
            Action::Pause => s.TryPauseAsync(),
            Action::Next => s.TrySkipNextAsync(),
            Action::Previous => s.TrySkipPreviousAsync(),
        };
        if done.and_then(|d| d.join()).map_err(failed)? { Ok(Some(())) } else { Err(NOT_NOW.to_string()) }
    }

    pub fn spotify_installed() -> bool {
        winreg::RegKey::predef(winreg::enums::HKEY_CLASSES_ROOT).open_subkey("spotify").is_ok()
    }
}

/// Linux: MPRIS, the media controls that Spotify, browsers, VLC and most players offer on D-Bus.
#[cfg(target_os = "linux")]
mod win {
    use super::*;
    use zbus::blocking::{fdo::DBusProxy, Connection, Proxy};

    const PREFIX: &str = "org.mpris.MediaPlayer2.";

    fn players(bus: &Connection, what: Action, only: &str) -> zbus::Result<Vec<(Proxy<'static>, Player)>> {
        let mut out = Vec::new();
        for name in DBusProxy::new(bus)?.list_names()? {
            let Some(id) = name.as_str().strip_prefix(PREFIX).map(str::to_lowercase) else { continue };
            // playerctld only repeats another player; Clarus's own window can be a player too
            if id.starts_with("playerctld") || id.contains("clarus") || !id.contains(only) {
                continue;
            }
            // a player that closes while we look is skipped
            let Ok(p) = Proxy::new(bus, name.to_string(), "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player") else { continue };
            let Ok(status) = p.get_property::<String>("PlaybackStatus") else { continue };
            let can = p.get_property::<bool>(match what {
                Action::Play => "CanPlay",
                Action::Pause => "CanPause",
                Action::Next => "CanGoNext",
                Action::Previous => "CanGoPrevious",
            });
            let flags = Player { spotify: id.contains("spotify"), current: status == "Paused", playing: status == "Playing", can: can.unwrap_or(false) };
            out.push((p, flags));
        }
        Ok(out)
    }

    /// Ok(None): no player to do it.
    pub fn press(what: Action, only: &str) -> Result<Option<()>, String> {
        let failed = |e: zbus::Error| {
            crate::log::write("media", &format!("{what:?}: {e}"));
            NOT_NOW.to_string()
        };
        let bus = Connection::session().map_err(failed)?;
        let list = players(&bus, what, only).map_err(failed)?;
        let flags: Vec<Player> = list.iter().map(|(_, p)| *p).collect();
        let Some(i) = choose(what, &flags) else { return Ok(None) };
        let (player, state) = &list[i];
        if what == Action::Play && state.playing {
            return Ok(Some(()));
        }
        if !state.can {
            return Err(NOT_NOW.to_string());
        }
        let method = match what {
            Action::Play => "Play",
            Action::Pause => "Pause",
            Action::Next => "Next",
            Action::Previous => "Previous",
        };
        player.call_method(method, &()).map_err(failed)?;
        Ok(Some(()))
    }

    pub fn spotify_installed() -> bool {
        !crate::util::run_tool("xdg-mime", &["query", "default", "x-scheme-handler/spotify"], 3000).stdout.is_empty()
    }
}

#[cfg(not(any(windows, target_os = "linux")))]
mod win {
    use super::*;
    pub fn press(_: Action, _: &str) -> Result<Option<()>, String> { Ok(None) }
    pub fn spotify_installed() -> bool { false }
}

/// Runs away from the window's thread, and gives up on a player that hangs.
async fn press(what: Action, spotify: bool) -> Result<Option<()>, String> {
    let job = tauri::async_runtime::spawn_blocking(move || win::press(what, if spotify { "spotify" } else { "" }));
    match tokio::time::timeout(Duration::from_secs(4), job).await {
        Ok(Ok(r)) => r,
        _ => Err(NOT_NOW.to_string()),
    }
}

/// what: play, pause, next or previous. player: "spotify", or anything else for
/// whatever is playing. "Play Spotify" opens Spotify first when it is closed.
#[tauri::command]
pub async fn media_control(app: tauri::AppHandle, what: String, player: String) -> Result<(), String> {
    use tauri_plugin_opener::OpenerExt;
    let spotify = player == "spotify";
    let what = action(&what).ok_or(NOT_NOW)?;
    if press(what, spotify).await?.is_some() {
        return Ok(());
    }
    if !(spotify && what == Action::Play) {
        return Err(nothing(spotify));
    }
    if !win::spotify_installed() {
        return Err("Spotify isn't installed on this PC.".into());
    }
    crate::log::write("media", "opening Spotify");
    app.opener().open_url("spotify:", None::<&str>).map_err(|e| e.to_string())?;
    // it shows up in Windows' media controls a few seconds after its window
    for _ in 0..20 {
        tokio::time::sleep(Duration::from_secs(1)).await;
        if let Ok(Some(())) = press(what, true).await {
            return Ok(());
        }
    }
    Err("Spotify is open, but it didn't start playing. Press play in Spotify once.".into())
}

#[cfg(test)]
mod tests {
    use super::*;

    const OFF: Player = Player { spotify: false, current: false, playing: false, can: true };

    #[test]
    fn picks_the_player() {
        let spotify = Player { spotify: true, ..OFF };
        let browser = Player { current: true, ..OFF };
        let on = |p: Player| Player { playing: true, ..p };
        // the one you hear, even when Windows shows the other one first
        for what in [Action::Pause, Action::Next, Action::Previous] {
            assert_eq!(choose(what, &[browser, on(spotify)]), Some(1), "{what:?}");
        }
        // a paused Spotify isn't skipped because a playing video has no next one
        assert_eq!(choose(Action::Next, &[Player { can: false, ..on(browser) }, spotify]), Some(0));
        // both playing: the one that can do it
        assert_eq!(choose(Action::Next, &[Player { can: false, ..on(browser) }, on(spotify)]), Some(1));
        assert_eq!(choose(Action::Pause, &[browser, spotify]), None);
        assert_eq!(choose(Action::Play, &[browser, spotify]), Some(0));
        assert_eq!(choose(Action::Play, &[OFF, spotify]), Some(1));
        assert_eq!(choose(Action::Play, &[Player { can: false, ..on(browser) }, spotify]), Some(1));
        assert_eq!(choose(Action::Play, &[]), None);
    }

    /// Against a real player: set CLARUS_MEDIA_APP to a part of its app ID (Linux: its MPRIS name).
    #[cfg(any(windows, target_os = "linux"))]
    #[test]
    #[ignore]
    fn real_player() {
        let only = std::env::var("CLARUS_MEDIA_APP").expect("CLARUS_MEDIA_APP").to_lowercase();
        assert!(!only.is_empty());
        for what in [Action::Pause, Action::Play, Action::Next, Action::Previous, Action::Pause] {
            assert_eq!(win::press(what, &only), Ok(Some(())), "{what:?}");
            std::thread::sleep(Duration::from_millis(1200));
        }
        assert_eq!(win::press(Action::Pause, &only), Ok(None));   // already paused
        assert_eq!(win::press(Action::Play, "no such player"), Ok(None));
    }
}
