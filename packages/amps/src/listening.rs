//! Listening controls never change a bus's capture signal.
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

#[derive(Clone, Copy, Debug, Default, Deserialize, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Mode {
	#[default]
	Automatic,
	Objects,
	Channels,
	Bypass,
}

#[derive(Clone, Debug, Default, Deserialize, PartialEq, Eq, Serialize)]
#[serde(default, deny_unknown_fields)]
pub struct Controls {
	pub game: Mode,
	pub music: Mode,
	pub applications: BTreeMap<String, Application>,
}

#[derive(Clone, Debug, Default, Deserialize, PartialEq, Eq, Serialize)]
#[serde(default, deny_unknown_fields)]
pub struct Application {
	pub already_binaural: bool,
	pub tracking: bool,
	pub head_relative: bool,
}

impl Controls {
	pub fn mode(&self, bus: &str) -> Mode {
		match bus {
			"game" => self.game,
			"music" => self.music,
			_ => Mode::Bypass,
		}
	}
}

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct State {
	pub requested: Mode,
	pub active: Mode,
	pub available: bool,
	pub reason: String,
	#[serde(default)]
	pub branches: Vec<Branch>,
	#[serde(default)]
	pub split: bool,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Branch {
	pub source: String,
	pub title: String,
	pub filter: Option<String>,
	pub active: bool,
	#[serde(default)]
	pub bypass: bool,
	#[serde(default)]
	pub application: String,
	#[serde(default)]
	pub tracking: String,
	#[serde(default)]
	pub buffering_ms: Option<f64>,
}

pub fn state(mode: Mode, available: bool) -> State {
	let active = if available && mode == Mode::Channels {
		Mode::Channels
	} else {
		Mode::Bypass
	};
	State {
		branches: Vec::new(),
		split: false,
		requested: mode,
		active,
		available,
		reason: match (mode, available) {
			(Mode::Channels, true) => "Channel virtualization · listening only",
			(Mode::Channels, false) => "Listening filter unavailable · conventional playback",
			(Mode::Automatic, _) => "No verified spatial source · conventional playback",
			(Mode::Objects, _) => "Awaiting a verified object stream · conventional playback",
			(Mode::Bypass, _) => "Conventional playback",
		}
		.into(),
	}
}
