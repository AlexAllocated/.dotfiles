use crate::{control, BusSummary, Config, EndpointSummary, GraphSnapshot, MeterReading};
use anyhow::{bail, Context, Result};
use serde_json::{json, Value};
use std::{
	collections::{BTreeMap, BTreeSet},
	io::Read,
	path::PathBuf,
	process::{Child, Command, Stdio},
	sync::{
		atomic::{AtomicBool, Ordering},
		Arc, Mutex,
	},
	thread,
	time::{Duration, Instant},
};

const BUSES: [(&str, &str); 7] = [
	("game", "Game"),
	("music", "Media"),
	("comms", "Comms Audio"),
	("chatgpt", "AI Audio"),
	("chatgpt_in", "AI Mic"),
	("comms_send", "Comms Mic"),
	("clean_mic", "Clean Mic"),
];

fn command(program: &str, args: &[&str]) -> Result<String> {
	let output = Command::new(program)
		.args(args)
		.output()
		.with_context(|| format!("Starting {program}"))?;
	if !output.status.success() {
		bail!(
			"{program}: {}",
			String::from_utf8_lossy(&output.stderr).trim()
		);
	}
	Ok(String::from_utf8(output.stdout)?.trim().into())
}

fn dump() -> Result<Vec<Value>> {
	Ok(serde_json::from_str(&command("pw-dump", &[])?)?)
}

fn props(object: &Value) -> &Value {
	&object["info"]["props"]
}
fn text<'a>(value: &'a Value, key: &str) -> &'a str {
	value[key].as_str().unwrap_or("")
}
fn node<'a>(objects: &'a [Value], name: &str) -> Option<&'a Value> {
	objects
		.iter()
		.find(|o| o["type"] == "PipeWire:Interface:Node" && props(o)["node.name"] == name)
}
fn physical(p: &Value) -> bool {
	let name = text(p, "node.name");
	!name.starts_with("amps.")
		&& !name.starts_with("creator.bus.")
		&& !name.starts_with("creator.mic.")
		&& p["node.virtual"] != true
}

fn selected(objects: &[Value], input: bool) -> Option<EndpointSummary> {
	let key = if input {
		"default.audio.source"
	} else {
		"default.audio.sink"
	};
	let default = objects
		.iter()
		.filter_map(|o| o["metadata"].as_array())
		.flatten()
		.find(|m| m["key"] == key)
		.and_then(|m| m["value"]["name"].as_str());
	let class = if input { "Audio/Source" } else { "Audio/Sink" };
	let candidates: Vec<_> = objects
		.iter()
		.filter(|o| props(o)["media.class"] == class && physical(props(o)))
		.collect();
	let chosen = candidates
		.iter()
		.find(|o| Some(text(props(o), "node.name")) == default)
		.or_else(|| candidates.first())?;
	Some(endpoint(chosen, true))
}

fn endpoint(o: &Value, selected: bool) -> EndpointSummary {
	EndpointSummary {
		id: text(props(o), "node.name").into(),
		name: props(o)["node.description"]
			.as_str()
			.unwrap_or(text(props(o), "node.name"))
			.into(),
		selected,
	}
}

pub fn select_main_output(_: &Config, endpoint: &str) -> Result<()> {
	select(endpoint, false)
}
pub fn select_main_input(endpoint: &str) -> Result<()> {
	select(endpoint, true)
}
fn select(name: &str, input: bool) -> Result<()> {
	let objects = dump()?;
	let target = node(&objects, name).context("Audio device is no longer connected")?;
	let class = if input { "Audio/Source" } else { "Audio/Sink" };
	if props(target)["media.class"] != class || !physical(props(target)) {
		bail!("Select a physical audio device");
	}
	command("wpctl", &["set-default", &target["id"].to_string()])?;
	Ok(())
}

pub fn graph_snapshot(config: &Config) -> Result<GraphSnapshot> {
	let objects = dump()?;
	let main_input = selected(&objects, true);
	let main_output = selected(&objects, false);
	let devices = |input: bool| {
		objects
			.iter()
			.filter(|o| {
				props(o)["media.class"] == if input { "Audio/Source" } else { "Audio/Sink" }
					&& physical(props(o))
			})
			.map(|o| {
				endpoint(
					o,
					if input { &main_input } else { &main_output }
						.as_ref()
						.is_some_and(|e| e.id == text(props(o), "node.name")),
				)
			})
			.collect()
	};
	let online = BUSES
		.iter()
		.all(|(id, _)| node(&objects, &format!("amps.{id}")).is_some());
	Ok(GraphSnapshot {
		platform: "linux",
		engine_online: online,
		routing_ready: online,
		sample_rate: 48000,
		suppression: if config.noise_suppression.enabled {
			if config.noise_suppression.engine == "nvidia_afx" {
				"NVIDIA AFX (RTX)"
			} else {
				"DeepFilterNet3 (CPU)"
			}
		} else {
			"Bypassed"
		}
		.into(),
		suppression_engine: config.noise_suppression.engine.clone(),
		suppression_enabled: config.noise_suppression.enabled,
		suppression_intensity: crate::suppression_intensity(&config.noise_suppression),
		suppression_attenuation_limit_db: config.noise_suppression.attenuation_limit_db,
		input_devices: devices(true),
		output_devices: devices(false),
		main_input,
		main_output,
		devices: config.devices.clone(),
		session_override: None,
		session_input_override: None,
		buses: BUSES
			.iter()
			.map(|(id, name)| BusSummary {
				id,
				name: format!("AMPS {name}"),
				purpose: "PipeWire",
				spatial: None,
			})
			.collect(),
		patch_sources: crate::patch_sources(),
		patch_destinations: crate::patch_destinations(),
		patches: config.patchbay.connections.clone(),
		routes: config.routes.clone(),
		monitor_latency_ms: config.monitor.latency_ms,
		microphone_latency_ms: config.microphone.latency_ms,
	})
}

struct Process(Child);
impl Drop for Process {
	fn drop(&mut self) {
		let _ = self.0.kill();
		let _ = self.0.wait();
	}
}

// A listening worker may restart without taking down raw capture or communications.
struct ListeningWorker {
	process: Option<Process>,
	config: PathBuf,
	retry_at: Instant,
}
impl ListeningWorker {
	fn poll(&mut self) {
		if let Some(process) = &mut self.process {
			match process.0.try_wait() {
				Ok(None) => return,
				result => {
					tracing::warn!(
						?result,
						"Listening renderer exited; using conventional audio"
					);
					self.process = None;
					self.retry_at = Instant::now() + Duration::from_secs(2);
				}
			}
		}
		if Instant::now() < self.retry_at {
			return;
		}
		match Command::new("pipewire")
			.arg("-c")
			.arg(&self.config)
			.stdin(Stdio::null())
			.stdout(Stdio::null())
			.spawn()
		{
			Ok(child) => self.process = Some(Process(child)),
			Err(error) => {
				tracing::warn!(%error, "Cannot restart listening renderer");
				self.retry_at = Instant::now() + Duration::from_secs(2);
			}
		}
	}
}

fn bus(id: &str, name: &str) -> Result<Process> {
	let channels = if id == "game" { "8" } else { "2" };
	let positions = if id == "game" {
		"[ FL FR FC LFE RL RR SL SR ]"
	} else {
		"[ FL FR ]"
	};
	let capture = json!({"adapter.auto-port-config":{"mode":"dsp","monitor":false,"position":"preserve"},"node.name":format!("amps.{id}.sink"),"node.description":format!("AMPS {name}"),
		"media.class":"Audio/Sink","node.virtual":true,"node.autoconnect":false,"priority.session":0});
	let playback = json!({"adapter.auto-port-config":{"mode":"dsp","monitor":false,"position":"preserve"},"node.name":format!("amps.{id}"),"node.description":format!("AMPS {name}"),
		"media.class":"Audio/Source","node.virtual":true,"node.autoconnect":false,"priority.session":0});
	Ok(Process(
		Command::new("pw-loopback")
			.args([
				"--name",
				&format!("amps-{id}"),
				"--channels",
				channels,
				"--channel-map",
				positions,
				"--latency",
				"20",
				"--capture-props",
				&capture.to_string(),
				"--playback-props",
				&playback.to_string(),
			])
			.stdin(Stdio::null())
			.stdout(Stdio::null())
			.spawn()?,
	))
}

fn filter_config(plugin: &str, engine: &str) -> Value {
	let mut value = json!({
		"context.properties": {"core.daemon":false},
		"context.spa-libs": {"audio.convert.*":"audioconvert/libspa-audioconvert","support.*":"support/libspa-support"},
		"context.modules": [
			{"name":"libpipewire-module-rt","flags":["ifexists","nofail"]},
			{"name":"libpipewire-module-protocol-native"},
			{"name":"libpipewire-module-client-node"},
			{"name":"libpipewire-module-adapter"},
			{"name":"libpipewire-module-filter-chain","args":{
				"node.description":"AMPS Noise Suppression","audio.rate":48000,"audio.channels":1,"audio.position":["MONO"],
				"capture.props":{"node.name":"amps.filter.input","node.autoconnect":false},
				"playback.props":{"node.name":"amps.filter.output","node.autoconnect":false},
				"filter.graph":{"nodes":[{"type":"ladspa","name":"denoise","plugin":plugin,"label":"deep_filter_mono",
					"control":{"Attenuation Limit (dB)":20.0,"Min processing threshold (dB)":-15.0,
						"Max ERB processing threshold (dB)":35.0,"Max DF processing threshold (dB)":35.0,
						"Min Processing Buffer (frames)":0.0,"Post Filter Beta":0.0}}],
					"inputs":["denoise:Audio In"],"outputs":["denoise:Audio Out"]}
			}}
		]
	});
	let args = &mut value["context.modules"][4]["args"];
	for side in ["capture.props", "playback.props"] {
		args[side]["adapter.auto-port-config"] =
			json!({"mode":"dsp","monitor":false,"position":"preserve"});
	}
	args["capture.props"]["node.name"] = format!("amps.filter.{engine}.input").into();
	args["playback.props"]["node.name"] = format!("amps.filter.{engine}.output").into();
	if engine == "nvidia_afx" {
		args["filter.graph"]["nodes"][0]["label"] = "linux_broadcast_bnr2".into();
		args["filter.graph"]["nodes"][0]["control"] = json!({"Intensity":0.5});
		args["filter.graph"]["inputs"] = json!(["denoise:Microphone Input"]);
		args["filter.graph"]["outputs"] = json!(["denoise:NVIDIA AFX Output"]);
	}
	value
}

fn listening_available(objects: &[Value], bus: &str) -> bool {
	node(objects, &format!("amps.listen.{bus}.input")).is_some_and(|n| n["info"]["state"] != "error")
		&& !ports(objects, &format!("amps.listen.{bus}"), "out").is_empty()
}

fn bypass_available(objects: &[Value], bus: &str) -> bool {
	node(objects, &format!("amps.listen.{bus}.dry.input"))
		.is_some_and(|n| n["info"]["state"] != "error")
		&& !ports(objects, &format!("amps.listen.{bus}.dry"), "out").is_empty()
}

fn binaural_outputs(config: &Config, objects: &[Value], bus: &str) -> BTreeSet<u64> {
	if config.listening.mode(bus) != crate::listening::Mode::Channels {
		return BTreeSet::new();
	}
	let inputs: BTreeSet<_> = ports(objects, &format!("amps.{bus}.sink"), "in")
		.into_iter()
		.map(|p| p.0)
		.collect();
	let incoming: BTreeSet<_> = objects
		.iter()
		.filter(|o| {
			o["type"] == "PipeWire:Interface:Link"
				&& o["info"]["input-port-id"]
					.as_u64()
					.is_some_and(|p| inputs.contains(&p))
		})
		.filter_map(|o| o["info"]["output-port-id"].as_u64())
		.collect();
	objects
		.iter()
		.filter(|o| {
			o["type"] == "PipeWire:Interface:Node"
				&& config
					.listening
					.applications
					.get(&application_key(o))
					.is_some_and(|a| a.already_binaural)
		})
		.flat_map(|o| {
			ports(objects, text(props(o), "node.name"), "out")
				.into_iter()
				.map(|p| p.0)
		})
		.filter(|p| incoming.contains(p))
		.collect()
}

fn listening_states(
	config: &Config,
	objects: &[Value],
) -> BTreeMap<String, crate::listening::State> {
	["game", "music"]
		.into_iter()
		.map(|bus| {
			let mut state = crate::listening::state(
				config.listening.mode(bus),
				listening_available(objects, bus),
			);
			let replacements: Vec<_> = object_branches(objects, bus)
				.into_iter()
				.filter(|b| replace_branch(config, bus, b) && state.available)
				.collect();
			let bypass = binaural_outputs(config, objects, bus);
			if !replacements.is_empty() || !bypass.is_empty() {
				state.active = if config.listening.mode(bus) == crate::listening::Mode::Channels {
					crate::listening::Mode::Channels
				} else if replacements.iter().any(|b| b.active) {
					crate::listening::Mode::Objects
				} else {
					crate::listening::Mode::Bypass
				};
				state.reason = if state.active == crate::listening::Mode::Channels {
					"Channel virtualization · already-binaural streams bypass".into()
				} else if state.active == crate::listening::Mode::Objects {
					"Verified object audio · other applications stay conventional".into()
				} else {
					"Object stream awaiting alignment · conventional playback".into()
				};
			}
			state.split = state.available
				&& (!replacements.is_empty() || (!bypass.is_empty() && bypass_available(objects, bus)));
			if !state.available {
				state.active = crate::listening::Mode::Bypass;
				state.reason = "Listening filter unavailable · conventional playback".into();
			} else if !bypass.is_empty() && !bypass_available(objects, bus) {
				state.active = crate::listening::Mode::Bypass;
				state.reason = "Application bypass unavailable · conventional playback".into();
			}
			let targets: BTreeSet<_> = ports(objects, &format!("amps.{bus}.sink"), "in")
				.into_iter()
				.map(|p| p.0)
				.collect();
			let source_ids: BTreeSet<_> = objects
				.iter()
				.filter(|o| {
					o["type"] == "PipeWire:Interface:Link"
						&& o["info"]["input-port-id"]
							.as_u64()
							.is_some_and(|p| targets.contains(&p))
				})
				.filter_map(|o| o["info"]["output-node-id"].as_u64())
				.collect();
			for source in objects.iter().filter(|o| {
				o["type"] == "PipeWire:Interface:Node"
					&& o["id"].as_u64().is_some_and(|id| source_ids.contains(&id))
			}) {
				let replacement = replacements
					.iter()
					.find(|b| b.source == text(props(source), "node.name"));
				state.branches.push(crate::listening::Branch {
					source: format!("stream_{}", source["id"]),
					title: props(source)["application.name"]
						.as_str()
						.unwrap_or(text(props(source), "node.name"))
						.into(),
					filter: replacement.map(|b| b.filter.clone()).or_else(|| {
						(state.available
							&& bypass_available(objects, bus)
							&& ports(objects, text(props(source), "node.name"), "out")
								.iter()
								.any(|p| bypass.contains(&p.0)))
						.then(|| format!("amps.listen.{bus}.dry"))
					}),
					bypass: replacement.is_none()
						&& ports(objects, text(props(source), "node.name"), "out")
							.iter()
							.any(|p| bypass.contains(&p.0)),
					active: replacement.is_some_and(|b| b.active),
					buffering_ms: replacement
						.and_then(|b| node(objects, &b.filter))
						.and_then(|n| {
							let value = &props(n)["spatial.buffering.ms"];
							value.as_f64().or_else(|| value.as_str()?.parse().ok())
						})
						.filter(|value| value.is_finite() && (0.0..=10000.0).contains(value)),
					application: application_key(source),
					tracking: replacement
						.and_then(|b| node(objects, &b.filter))
						.map(|n| text(props(n), "spatial.tracking.state").to_owned())
						.unwrap_or_else(|| "off".into()),
				});
			}
			(bus.into(), state)
		})
		.collect()
}

// The conventional stereo capture/downmix is a separate, immutable graph.
// Listening controls can never address this node or its coefficients.
fn downmix_config() -> Value {
	let channels = ["FL", "FR", "FC", "LFE", "RL", "RR", "SL", "SR"];
	let mut nodes: Vec<Value> = channels
		.iter()
		.map(|c| json!({"type":"builtin", "name":c, "label":"copy"}))
		.collect();
	let mut links = Vec::new();
	for (ear, inputs) in [
		("left", ["FL", "FC", "LFE", "RL", "SL"]),
		("right", ["FR", "FC", "LFE", "RR", "SR"]),
	] {
		nodes.push(json!({"type":"builtin", "name":ear, "label":"mixer",
			"control":{"Gain 1":1.0,"Gain 2":0.70710678,"Gain 3":0.5,"Gain 4":0.70710678,"Gain 5":0.70710678}}));
		for (i, channel) in inputs.iter().enumerate() {
			links.push(json!({"output":format!("{channel}:Out"),"input":format!("{ear}:In {}",i+1)}));
		}
	}
	let mut client = filter_config("", "downmix");
	client["context.modules"][4]["args"] = json!({
		"node.description":"AMPS Game Conventional Stereo", "audio.rate":48000,
		"capture.props":{"node.name":"amps.game.stereo.input","audio.channels":8,"audio.position":channels,
			"node.autoconnect":false,"node.virtual":true,"adapter.auto-port-config":{"mode":"dsp","monitor":false,"position":"preserve"}},
		"playback.props":{"node.name":"amps.game.stereo","audio.channels":2,"audio.position":["FL","FR"],
			"node.autoconnect":false,"node.virtual":true,"adapter.auto-port-config":{"mode":"dsp","monitor":false,"position":"preserve"}},
		"filter.graph":{"nodes":nodes,"links":links,"inputs":channels.map(|c|format!("{c}:In")),"outputs":["left:Out","right:Out"]}
	});
	client
}

type Links = BTreeSet<(u64, u64)>;
fn ports(objects: &[Value], name: &str, direction: &str) -> Vec<(u64, String)> {
	let Some(n) = node(objects, name) else {
		return vec![];
	};
	objects
		.iter()
		.filter(|o| {
			o["type"] == "PipeWire:Interface:Port"
				&& props(o)["node.id"] == n["id"]
				&& props(o)["port.direction"] == direction
		})
		.filter_map(|o| Some((o["id"].as_u64()?, text(props(o), "audio.channel").into())))
		.collect()
}
fn wire(objects: &[Value], source: &str, target: &str, links: &mut Links) -> bool {
	let outputs = ports(objects, source, "out");
	let inputs = ports(objects, target, "in");
	if outputs.is_empty() || inputs.is_empty() {
		return false;
	}
	for (input, channel) in &inputs {
		if let Some((output, _)) = outputs
			.iter()
			.find(|(_, c)| c == channel)
			.or_else(|| outputs.first())
		{
			links.insert((*output, *input));
		}
	}
	true
}

struct ObjectBranch {
	source: String,
	application: String,
	filter: String,
	verified: bool,
	active: bool,
}

fn application_key(source: &Value) -> String {
	let binary = text(props(source), "application.process.binary");
	let name = text(props(source), "application.name");
	// Pulse sees the shared Wine loader as the Unix executable. Wine's context
	// name identifies the Windows application; otherwise every game would share
	// one already-binaural/tracking override.
	if matches!(
		binary.rsplit('/').next().unwrap_or(binary),
		"wine" | "wine64" | "wine-preloader" | "wine64-preloader"
	) && !name.is_empty()
	{
		format!("wine:{name}")
	} else if !binary.is_empty() {
		binary.into()
	} else {
		name.into()
	}
}

// Establish identity from one Wine stream and its complete conventional route.
// Process names are not unique enough: one process can own several streams.
fn object_branches(objects: &[Value], bus: &str) -> Vec<ObjectBranch> {
	let bus_ports: BTreeMap<_, _> = ports(objects, &format!("amps.{bus}.sink"), "in")
		.into_iter()
		.collect();
	let existing: Links = objects
		.iter()
		.filter(|o| o["type"] == "PipeWire:Interface:Link")
		.filter_map(|o| {
			Some((
				o["info"]["output-port-id"].as_u64()?,
				o["info"]["input-port-id"].as_u64()?,
			))
		})
		.collect();
	let mut branches = Vec::new();
	if bus_ports.len() != 8 {
		return branches;
	}
	for source in objects
		.iter()
		.filter(|o| o["type"] == "PipeWire:Interface:Node")
	{
		let identity = text(props(source), "wine.spatial.stream");
		if identity.len() != 16
			|| !identity.bytes().all(|c| c.is_ascii_hexdigit())
			|| objects
				.iter()
				.filter(|o| {
					o["type"] == "PipeWire:Interface:Node"
						&& text(props(o), "wine.spatial.stream") == identity
				})
				.count() != 1
		{
			continue;
		}
		let name = text(props(source), "node.name");
		if objects
			.iter()
			.filter(|o| o["type"] == "PipeWire:Interface:Node" && text(props(o), "node.name") == name)
			.count()
			!= 1
		{
			continue;
		}
		let outputs = ports(objects, name, "out");
		let filter_name = format!("spatial.{identity}");
		let Some(filter) = node(objects, &filter_name) else {
			continue;
		};
		if props(filter)["spatial.kind"] != "aligned-objects"
			|| filter["info"]["state"] == "error"
			|| text(props(filter), "spatial.stream") != identity
			|| ports(objects, &filter_name, "in").len() != 8
			|| ports(objects, &filter_name, "out").len() != 2
			|| outputs.len() != 8
		{
			continue;
		}
		if !outputs.iter().all(|(output, channel)| {
			bus_ports.iter().any(|(input, target_channel)| {
				channel == target_channel && existing.contains(&(*output, *input))
			})
		}) {
			continue;
		}
		branches.push(ObjectBranch {
			source: name.into(),
			application: application_key(source),
			filter: filter_name,
			verified: props(filter)["spatial.verified"] == true,
			active: props(filter)["spatial.active"] == true,
		});
	}
	branches
}

fn uses_objects(config: &Config, bus: &str) -> bool {
	matches!(
		config.listening.mode(bus),
		crate::listening::Mode::Automatic | crate::listening::Mode::Objects
	)
}

fn replace_branch(config: &Config, bus: &str, branch: &ObjectBranch) -> bool {
	branch.verified
		&& (uses_objects(config, bus)
			|| (config.listening.mode(bus) == crate::listening::Mode::Channels
				&& config
					.listening
					.applications
					.get(&branch.application)
					.is_some_and(|s| s.already_binaural)))
}

// Reproduce each incoming channel connection on the listening branch. Keep
// the original source-to-capture links entirely outside AMPS's owned link set.
fn ordinary_listening_branches(
	objects: &[Value],
	bus: &str,
	objects_out: &BTreeSet<u64>,
	links: &mut Links,
) {
	route_listening_inputs(
		objects,
		bus,
		&format!("amps.listen.{bus}.input"),
		objects_out,
		links,
	);
}
fn route_listening_inputs(
	objects: &[Value],
	bus: &str,
	target: &str,
	excluded: &BTreeSet<u64>,
	links: &mut Links,
) {
	let raw: BTreeMap<_, _> = ports(objects, &format!("amps.{bus}.sink"), "in")
		.into_iter()
		.collect();
	let listening = ports(objects, target, "in");
	for link in objects
		.iter()
		.filter(|o| o["type"] == "PipeWire:Interface:Link")
	{
		let (Some(output), Some(input)) = (
			link["info"]["output-port-id"].as_u64(),
			link["info"]["input-port-id"].as_u64(),
		) else {
			continue;
		};
		if excluded.contains(&output) {
			continue;
		}
		if let Some(channel) = raw.get(&input) {
			if let Some((destination, _)) = listening.iter().find(|(_, c)| c == channel) {
				links.insert((output, *destination));
			}
		}
	}
}
fn plan(config: &Config, objects: &[Value]) -> (Links, BTreeMap<String, String>) {
	let mut links = Links::new();
	let mut unavailable = BTreeMap::new();
	let mut replacements: BTreeMap<String, Vec<ObjectBranch>> = BTreeMap::new();
	let mut dry_buses = BTreeSet::new();
	wire(objects, "amps.game", "amps.game.stereo.input", &mut links);
	for bus in ["game", "music"] {
		let branches = object_branches(objects, bus);
		// Feed candidates while keeping conventional listening until alignment
		// has actually succeeded. No handshake-only automatic activation.
		for branch in &branches {
			wire(objects, &branch.source, &branch.filter, &mut links);
		}
		let selected: Vec<_> = branches
			.into_iter()
			.filter(|b| replace_branch(config, bus, b) && listening_available(objects, bus))
			.collect();
		let dry = if listening_available(objects, bus) && bypass_available(objects, bus) {
			binaural_outputs(config, objects, bus)
		} else {
			BTreeSet::new()
		};
		if selected.is_empty() && dry.is_empty() {
			wire(
				objects,
				&format!("amps.{bus}"),
				&format!("amps.listen.{bus}.input"),
				&mut links,
			);
		} else {
			let object_outputs: BTreeSet<_> = selected
				.iter()
				.flat_map(|b| ports(objects, &b.source, "out").into_iter().map(|p| p.0))
				.collect();
			let excluded = object_outputs.union(&dry).copied().collect();
			ordinary_listening_branches(objects, bus, &excluded, &mut links);
			let dry: BTreeSet<_> = dry.difference(&object_outputs).copied().collect();
			if !dry.is_empty() {
				let all: BTreeSet<_> = objects
					.iter()
					.filter(|o| o["type"] == "PipeWire:Interface:Port")
					.filter_map(|o| o["id"].as_u64())
					.collect();
				route_listening_inputs(
					objects,
					bus,
					&format!("amps.listen.{bus}.dry.input"),
					&all.difference(&dry).copied().collect(),
					&mut links,
				);
				dry_buses.insert(bus.to_owned());
			}
			replacements.insert(bus.into(), selected);
		}
	}
	if let Some(input) = selected(objects, true) {
		if config.noise_suppression.enabled {
			let filter = format!("amps.filter.{}", config.noise_suppression.engine);
			wire(objects, &input.id, &format!("{filter}.input"), &mut links);
			wire(
				objects,
				&format!("{filter}.output"),
				"amps.clean_mic.sink",
				&mut links,
			);
		} else {
			wire(objects, &input.id, "amps.clean_mic.sink", &mut links);
		}
	}
	for patch in &config.patchbay.connections {
		let source = if patch.source == "phone" {
			objects
				.iter()
				.find(|o| {
					props(o)["media.class"] == "Audio/Source"
						&& text(props(o), "node.name").starts_with("bluez_input.")
						&& (props(o)["api.bluez5.profile"] == "a2dp-source"
							|| props(o)["factory.name"] == "api.bluez5.a2dp.source")
				})
				.map(|o| text(props(o), "node.name").into())
				.unwrap_or_default()
		} else if let Some(d) = config.devices.iter().find(|d| d.id == patch.source) {
			d.endpoint_id.clone()
		} else {
			format!("amps.{}", patch.source)
		};
		let target = if matches!(patch.destination.as_str(), "monitor" | "main_output") {
			selected(objects, false).map(|e| e.id).unwrap_or_default()
		} else if let Some(d) = config.devices.iter().find(|d| d.id == patch.destination) {
			d.endpoint_id.clone()
		} else {
			format!("amps.{}.sink", patch.destination)
		};
		let source = if matches!(patch.destination.as_str(), "monitor" | "main_output")
			&& matches!(patch.source.as_str(), "game" | "music")
			&& listening_available(objects, &patch.source)
		{
			format!("amps.listen.{}", patch.source)
		} else if patch.source == "game" && ports(objects, &target, "in").len() <= 2 {
			"amps.game.stereo".into()
		} else {
			source
		};
		if matches!(patch.destination.as_str(), "monitor" | "main_output") {
			if dry_buses.contains(&patch.source) {
				wire(
					objects,
					&format!("amps.listen.{}.dry", patch.source),
					&target,
					&mut links,
				);
			}
			if let Some(branches) = replacements.get(&patch.source) {
				for branch in branches {
					wire(objects, &branch.filter, &target, &mut links);
				}
			}
		}
		if !wire(objects, &source, &target, &mut links) {
			unavailable.insert(
				format!("{}:{}", patch.source, patch.destination),
				"Waiting for audio device".into(),
			);
		}
	}
	(links, unavailable)
}

struct Backend {
	links: Links,
	config: Config,
	spatial_output: String,
	filter_state: String,
	routes: String,
	object_controls: String,
	recenter_sequence: i32,
}
impl Backend {
	fn apply(&mut self, config: &Config) -> Result<BTreeMap<String, String>> {
		let mut objects = dump()?;
		let routes = serde_json::to_string(&config.routes)?;
		if routes != self.routes {
			command(
				"pw-metadata",
				&[
					"-n",
					"default",
					"0",
					"amps.routes",
					&routes,
					"Spa:String:JSON",
				],
			)?;
			self.routes = routes;
		}
		let spatial_state = format!(
			"{:?}:{:?}:{:?}",
			config.listening,
			["game", "music"].map(|bus| (
				bypass_available(&objects, bus),
				binaural_outputs(config, &objects, bus)
			)),
			["game", "music"].map(|bus| node(&objects, &format!("amps.listen.{bus}.input"))
				.map(|n| (n["id"].clone(), n["info"]["state"].clone())))
		);
		if spatial_state != self.spatial_output {
			let mut applied = true;
			for bus in ["game", "music"] {
				if !listening_available(&objects, bus) {
					continue;
				}
				if let Some(filter) = node(&objects, &format!("amps.listen.{bus}.input")) {
					let wet = if config.listening.mode(bus) == crate::listening::Mode::Channels
						&& (binaural_outputs(config, &objects, bus).is_empty()
							|| bypass_available(&objects, bus))
					{
						1.0
					} else {
						0.0
					};
					let param = json!({"params":["selectL:Gain 1",wet,"selectL:Gain 2",1.0-wet,"selectR:Gain 1",wet,"selectR:Gain 2",1.0-wet]});
					if let Err(error) = command(
						"pw-cli",
						&[
							"set-param",
							&filter["id"].to_string(),
							"Props",
							&param.to_string(),
						],
					) {
						tracing::warn!(%error, bus, "Listening control unavailable; using conventional audio");
						applied = false;
						// A renderer can disappear between discovery and this write.
						// Keep the raw engine running and retry the control next pass.
						objects.retain(|object| {
							!matches!(text(props(object), "node.name"), name if name == format!("amps.listen.{bus}.input") || name == format!("amps.listen.{bus}"))
						});
					}
				}
			}
			if applied {
				self.spatial_output = spatial_state;
			}
		}
		let candidates: Vec<_> = ["game", "music"]
			.into_iter()
			.flat_map(|bus| {
				object_branches(&objects, bus)
					.into_iter()
					.map(move |branch| (bus, branch))
			})
			.collect();
		let object_controls = format!(
			"{:?}:{:?}",
			config.listening,
			candidates
				.iter()
				.map(|(_, b)| (
					&b.filter,
					node(&objects, &b.filter).map(|n| n["id"].clone())
				))
				.collect::<Vec<_>>()
		);
		if object_controls != self.object_controls {
			let mut applied = true;
			for (bus, branch) in candidates {
				let settings = config
					.listening
					.applications
					.get(&branch.application)
					.cloned()
					.unwrap_or_default();
				let Some(filter) = node(&objects, &branch.filter) else {
					continue;
				};
				let param = json!({"params":["spatial.tracking", settings.tracking && uses_objects(config, bus),
					"spatial.head-relative", settings.head_relative, "spatial.bypass", settings.already_binaural || !uses_objects(config, bus)]});
				if let Err(error) = command(
					"pw-cli",
					&[
						"set-param",
						&filter["id"].to_string(),
						"Props",
						&param.to_string(),
					],
				) {
					tracing::warn!(%error, "Object listening control unavailable; using conventional audio");
					applied = false;
					objects.retain(|o| text(props(o), "node.name") != branch.filter);
				}
			}
			if applied {
				self.object_controls = object_controls;
			}
		}
		let filter_name = format!("amps.filter.{}.input", config.noise_suppression.engine);
		if config.noise_suppression.enabled {
			if let Some(filter) = node(&objects, &filter_name) {
				if filter["info"]["state"] == "error" {
					bail!("Noise filter failed: {}", filter["info"]["error"]);
				}
			}
		}
		if config.noise_suppression.enabled && node(&objects, &filter_name).is_none() {
			bail!(
				"Selected noise filter is not running: {}",
				config.noise_suppression.engine
			);
		}
		let (desired, unavailable) = plan(config, &objects);
		let present: Links = objects
			.iter()
			.filter(|o| o["type"] == "PipeWire:Interface:Link")
			.filter_map(|o| {
				Some((
					o["info"]["output-port-id"].as_u64()?,
					o["info"]["input-port-id"].as_u64()?,
				))
			})
			.collect();
		self.links.retain(|link| present.contains(link));
		for (out, input) in self.links.difference(&desired).copied().collect::<Vec<_>>() {
			command("pw-link", &["-d", &out.to_string(), &input.to_string()])?;
			self.links.remove(&(out, input));
		}
		for (out, input) in desired.difference(&self.links).copied().collect::<Vec<_>>() {
			command("pw-link", &[&out.to_string(), &input.to_string()])?;
			self.links.insert((out, input));
		}
		if let Some(filter) = node(&objects, &filter_name) {
			let state = format!(
				"{}:{}:{}",
				filter_name, filter["id"], filter["info"]["state"]
			);
			if self.config.noise_suppression != config.noise_suppression || self.filter_state != state
			{
				let param = if config.noise_suppression.engine == "nvidia_afx" {
					json!({"params":["denoise:Intensity", crate::suppression_intensity(&config.noise_suppression) as f32 / 100.0]})
				} else {
					json!({"params":["denoise:Attenuation Limit (dB)", config.noise_suppression.attenuation_limit_db,
						"denoise:Post Filter Beta",config.noise_suppression.post_filter_beta]})
				};
				command(
					"pw-cli",
					&[
						"set-param",
						&filter["id"].to_string(),
						"Props",
						&param.to_string(),
					],
				)?;
				self.filter_state = state;
			}
		}
		self.config = config.clone();
		Ok(unavailable)
	}
}
impl control::Backend for Backend {
	type Staged = (Config, Config);
	fn recenter(&mut self, application: &str) -> Result<()> {
		let objects = dump()?;
		let filters: Vec<_> = ["game", "music"]
			.into_iter()
			.flat_map(|bus| object_branches(&objects, bus))
			.filter(|b| b.application == application)
			.filter_map(|b| node(&objects, &b.filter))
			.filter(|n| props(n)["spatial.tracking.state"] == "active")
			.collect();
		if filters.is_empty() {
			bail!("This application has no active tracked listening stream");
		}
		self.recenter_sequence = self.recenter_sequence.checked_add(1).unwrap_or(1);
		let param = json!({"params":["spatial.recenter",self.recenter_sequence]});
		for filter in filters {
			command(
				"pw-cli",
				&[
					"set-param",
					&filter["id"].to_string(),
					"Props",
					&param.to_string(),
				],
			)?;
		}
		Ok(())
	}
	fn stage(&mut self, previous: &Config, next: &Config) -> Result<Self::Staged> {
		if next.noise_suppression.enabled
			&& node(
				&dump()?,
				&format!("amps.filter.{}.input", next.noise_suppression.engine),
			)
			.is_none()
		{
			bail!(
				"Selected noise filter has not initialized: {}",
				next.noise_suppression.engine
			);
		}
		Ok((previous.clone(), next.clone()))
	}
	fn activate(&mut self, staged: &mut Self::Staged) -> Result<()> {
		self.apply(&staged.1).map(|_| ())
	}
	fn rollback(&mut self, staged: Self::Staged) -> Result<()> {
		self.apply(&staged.0).map(|_| ())
	}
	fn finish(&mut self, _: Self::Staged) {}
}

pub fn run(config: Config, path: PathBuf, stop: Arc<AtomicBool>) -> Result<()> {
	let _lock = control::EngineLock::acquire(&path)?;
	let existing = dump()?;
	if existing
		.iter()
		.any(|o| text(props(o), "node.name").starts_with("amps."))
	{
		bail!("AMPS nodes already exist; stop the other engine first");
	}
	let mut children: Vec<Process> = Vec::new();
	let mut listening_workers = Vec::new();
	let spatial: Value = match std::env::var("AMPS_SPATIAL_FILTERS") {
		Ok(file) => serde_json::from_slice(&std::fs::read(file)?)?,
		Err(_) => json!({}),
	};
	for (id, name) in BUSES {
		children.push(bus(id, name)?);
		if let Some(args) = spatial.get(id) {
			let mut args = args.clone();
			for (side, node_name, class) in [
				(
					"capture.props",
					format!("amps.listen.{id}.input"),
					"Stream/Input/Audio",
				),
				(
					"playback.props",
					format!("amps.listen.{id}"),
					"Stream/Output/Audio",
				),
			] {
				args[side]["node.name"] = node_name.into();
				args[side]["node.description"] = format!("AMPS {name} Listening").into();
				args[side]["media.class"] = class.into();
				args[side]["node.autoconnect"] = false.into();
				args[side]["node.virtual"] = true.into();
				args[side]["node.passive"] = false.into();
				args[side]["priority.session"] = 0.into();
				args[side]["amps.spatial"] = true.into();
				args[side]["adapter.auto-port-config"] =
					json!({"mode":"dsp","monitor":false,"position":"preserve"});
			}
			let mut client = filter_config("", "spatial");
			client["context.modules"][4]["args"] = args;
			let file = path.with_file_name(format!("pipewire-{id}.conf"));
			control::atomic_write(&file, &serde_json::to_vec(&client)?)?;
			let mut worker = ListeningWorker {
				process: None,
				config: file,
				retry_at: Instant::now(),
			};
			worker.poll();
			listening_workers.push(worker);
			let mut dry = downmix_config();
			dry["context.modules"][4]["args"]["capture.props"]["node.name"] =
				format!("amps.listen.{id}.dry.input").into();
			dry["context.modules"][4]["args"]["playback.props"]["node.name"] =
				format!("amps.listen.{id}.dry").into();
			dry["context.modules"][4]["args"]["node.description"] =
				format!("AMPS {name} Listening Bypass").into();
			let file = path.with_file_name(format!("pipewire-{id}-bypass.conf"));
			control::atomic_write(&file, &serde_json::to_vec(&dry)?)?;
			let mut worker = ListeningWorker {
				process: None,
				config: file,
				retry_at: Instant::now(),
			};
			worker.poll();
			listening_workers.push(worker);
		}
	}
	let downmix_file = path.with_file_name("pipewire-game-downmix.conf");
	control::atomic_write(&downmix_file, &serde_json::to_vec(&downmix_config())?)?;
	children.push(Process(
		Command::new("pipewire")
			.arg("-c")
			.arg(downmix_file)
			.stdin(Stdio::null())
			.stdout(Stdio::null())
			.spawn()?,
	));
	for (engine, variable) in [
		("deepfilternet3", "AMPS_DEEPFILTER_PLUGIN"),
		("nvidia_afx", "AMPS_NVIDIA_PLUGIN"),
	] {
		let plugin = std::env::var(variable).with_context(|| format!("Missing {variable}"))?;
		let filter_file = path.with_file_name(format!("pipewire-{engine}.conf"));
		control::atomic_write(
			&filter_file,
			&serde_json::to_vec(&filter_config(&plugin, engine))?,
		)?;
		children.push(Process(
			Command::new("pipewire")
				.arg("-c")
				.arg(&filter_file)
				.stdin(Stdio::null())
				.stdout(Stdio::null())
				.spawn()?,
		));
	}
	let mut ready = false;
	for _ in 0..600 {
		let objects = dump()?;
		if BUSES
			.iter()
			.all(|(id, _)| !ports(&objects, &format!("amps.{id}"), "out").is_empty())
			&& !ports(&objects, "amps.game.stereo", "out").is_empty()
			&& !ports(&objects, "amps.filter.nvidia_afx.input", "in").is_empty()
			&& !ports(&objects, "amps.filter.deepfilternet3.input", "in").is_empty()
		{
			ready = true;
			break;
		}
		thread::sleep(Duration::from_millis(50));
	}
	if !ready {
		bail!("PipeWire did not create all AMPS nodes");
	}
	let mut initial = config.clone();
	initial.noise_suppression.attenuation_limit_db = -1.0;
	let mut backend = Backend {
		recenter_sequence: 0,
		object_controls: String::new(),
		links: Links::new(),
		config: initial,
		spatial_output: "uninitialized".into(),
		filter_state: String::new(),
		routes: String::new(),
	};
	let mut server = control::Server::new(&path, config.clone())?;
	server.status.unavailable_routes = backend.apply(&config)?;
	server.status.listening_state = listening_states(&config, &dump()?);
	server.ready()?;
	let result = (|| -> Result<()> {
		while !stop.load(Ordering::Acquire) {
			for worker in &mut listening_workers {
				worker.poll();
			}
			for child in &mut children {
				if let Some(status) = child.0.try_wait()? {
					bail!("PipeWire audio worker exited: {status}");
				}
			}
			if let Some(request) = server.next_request()? {
				server.execute(&request, &mut backend)?;
			}
			server.status.unavailable_routes = backend.apply(server.config())?;
			let objects = dump()?;
			server.status.listening_state = listening_states(server.config(), &objects);
			server.status.input_name = selected(&objects, true).map(|e| e.name).unwrap_or_default();
			server.status.output_name = selected(&objects, false)
				.map(|e| e.name)
				.unwrap_or_default();
			server.publish()?;
			thread::sleep(Duration::from_millis(250));
		}
		Ok(())
	})();
	let _ = control::mark_offline(&path);
	drop(listening_workers);
	drop(children);
	result
}

pub fn print_devices() -> Result<()> {
	for object in dump()? {
		if physical(props(&object))
			&& matches!(
				text(props(&object), "media.class"),
				"Audio/Sink" | "Audio/Source"
			) {
			println!(
				"{}\t{}\t{}",
				text(props(&object), "media.class"),
				text(props(&object), "node.name"),
				text(props(&object), "node.description")
			);
		}
	}
	Ok(())
}

pub fn doctor(config: &Config) -> Result<()> {
	config.validate()?;
	let snapshot = graph_snapshot(config)?;
	if !snapshot.engine_online {
		bail!("AMPS PipeWire endpoints are not running");
	}
	if snapshot.main_input.is_none() || snapshot.main_output.is_none() {
		bail!("A physical input or output is missing");
	}
	println!("AMPS PipeWire graph online; input and output available");
	Ok(())
}
pub fn print_cable_endpoints(_: &Config) -> Result<()> {
	for (id, name) in BUSES {
		println!("{id}\tAMPS {name}\tamps.{id}.sink\tamps.{id}");
	}
	Ok(())
}
pub fn benchmark(_: &Config, _: u32) -> Result<()> {
	bail!("Use PipeWire profiler for native filter performance measurements")
}
pub fn levels(config: &Config, seconds: u32) -> Result<()> {
	let mut probe = MeterProbe::new(config)?;
	for _ in 0..seconds {
		thread::sleep(Duration::from_secs(1));
		println!("{}", serde_json::to_string(&probe.read())?);
	}
	Ok(())
}

pub struct CleanMicMonitor {
	_process: Process,
	output: String,
}
impl CleanMicMonitor {
	pub fn new(_: &Config) -> Result<Self> {
		let output = selected(&dump()?, false).context("No output connected")?;
		let process = Process(
			Command::new("pw-loopback")
				.args([
					"--name",
					"amps-mic-preview",
					"--capture",
					"amps.clean_mic",
					"--playback",
					&output.id,
					"--latency",
					"30",
				])
				.stdin(Stdio::null())
				.stdout(Stdio::null())
				.spawn()?,
		);
		Ok(Self {
			_process: process,
			output: output.name,
		})
	}
	pub fn output_name(&self) -> &str {
		&self.output
	}
}

pub struct MeterProbe {
	_processes: Vec<Process>,
	readings: Arc<Mutex<Vec<(Instant, MeterReading)>>>,
	identity: Vec<(String, String)>,
}
fn meter_targets(objects: &[Value], config: &Config) -> Vec<(String, String)> {
	let mut targets: Vec<_> = BUSES
		.iter()
		.filter(|(id, _)| node(objects, &format!("amps.{id}")).is_some())
		.map(|(id, _)| (id.replace('_', "-"), format!("amps.{id}")))
		.collect();
	if let Some(input) = selected(objects, true) {
		targets.push(("physical-mic".into(), input.id));
	}
	let processed = if config.noise_suppression.enabled {
		format!("amps.filter.{}.output", config.noise_suppression.engine)
	} else {
		selected(objects, true).map(|e| e.id).unwrap_or_default()
	};
	if !processed.is_empty() {
		targets.push(("processed-mic".into(), processed));
	}
	if let Some(output) = selected(objects, false) {
		targets.push(("monitor".into(), output.id));
	}
	for device in &config.devices {
		targets.push((device.id.clone(), device.endpoint_id.clone()));
	}
	targets
}
impl MeterProbe {
	pub fn new(config: &Config) -> Result<Self> {
		let objects = dump()?;
		let identity = meter_targets(&objects, config);
		let readings = Arc::new(Mutex::new(Vec::<(Instant, MeterReading)>::new()));
		let mut processes = Vec::new();
		for (id, target) in &identity {
			let sink = node(&objects, target).is_some_and(|n| props(n)["media.class"] == "Audio/Sink");
			let properties = format!(
				"{{ application.name = AMPS-Meter node.passive = true stream.capture.sink = {sink} }}"
			);
			let mut child = Command::new("pw-cat")
				.args([
					"--record",
					"--raw",
					"--format",
					"f32",
					"--rate",
					"48000",
					"--channels",
					"1",
					"--target",
					target,
					"--latency",
					"40ms",
					"--properties",
					&properties,
					"-",
				])
				.stdin(Stdio::null())
				.stdout(Stdio::piped())
				.stderr(Stdio::null())
				.spawn()?;
			let mut output = child.stdout.take().context("Missing meter pipe")?;
			processes.push(Process(child));
			let state = readings.clone();
			let id = id.clone();
			thread::spawn(move || {
				let mut bytes = [0u8; 4096];
				while output.read_exact(&mut bytes).is_ok() {
					let samples: Vec<f32> = bytes
						.chunks_exact(4)
						.map(|b| f32::from_le_bytes(b.try_into().unwrap()))
						.collect();
					let peak = samples.iter().fold(0.0f32, |p, s| p.max(s.abs()));
					let reading = MeterReading {
						id: id.clone(),
						peak,
						dbfs: 20.0 * peak.max(1e-9).log10(),
						waveform: samples
							.chunks(8)
							.map(|s| {
								s.iter()
									.copied()
									.max_by(|a, b| a.abs().total_cmp(&b.abs()))
									.unwrap_or(0.0)
							})
							.collect(),
					};
					if let Ok(mut readings) = state.lock() {
						readings.retain(|(_, r)| r.id != id);
						readings.push((Instant::now(), reading));
					}
				}
			});
		}
		Ok(Self {
			_processes: processes,
			readings,
			identity,
		})
	}
	pub fn read(&mut self) -> Vec<MeterReading> {
		self
			.readings
			.lock()
			.map(|readings| {
				readings
					.iter()
					.map(|(time, reading)| {
						let mut reading = reading.clone();
						if time.elapsed() > Duration::from_millis(250) {
							reading.peak = 0.0;
							reading.dbfs = -180.0;
							reading.waveform.fill(0.0);
						}
						reading
					})
					.collect()
			})
			.unwrap_or_default()
	}
	pub fn is_current(&self, config: &Config) -> Result<bool> {
		Ok(self.identity == meter_targets(&dump()?, config))
	}
}
pub fn meter_snapshot(config: &Config) -> Result<Vec<MeterReading>> {
	let mut probe = MeterProbe::new(config)?;
	thread::sleep(Duration::from_millis(100));
	Ok(probe.read())
}

#[cfg(test)]
mod tests {
	use super::*;
	fn fixture_node(graph: &mut Vec<Value>, id: u64, name: &str, input: bool, channels: &[&str]) {
		graph.push(json!({"id":id,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":name}}}));
		for (index, channel) in channels.iter().enumerate() {
			graph.push(json!({"id":id*100+index as u64,"type":"PipeWire:Interface:Port","info":{"props":{"node.id":id,"audio.channel":channel,"port.direction":if input {"in"} else {"out"}}}}));
		}
	}
	#[test]
	fn wine_games_do_not_share_the_loader_application_key() {
		let first = json!({"info":{"props":{"application.process.binary":"wine-preloader", "application.name":"GameOne.exe"}}});
		let second = json!({"info":{"props":{"application.process.binary":"wine-preloader", "application.name":"GameTwo.exe"}}});
		assert_eq!(application_key(&first), "wine:GameOne.exe");
		assert_ne!(application_key(&first), application_key(&second));
		let native = json!({"info":{"props":{"application.process.binary":"player", "application.name":"GameOne.exe"}}});
		assert_eq!(application_key(&native), "player");
	}
	#[test]
	fn object_replacement_keeps_other_sources_and_capture_routes() {
		let mut graph = Vec::new();
		let channels = ["FL", "FR", "FC", "LFE", "RL", "RR", "SL", "SR"];
		fixture_node(&mut graph, 1, "amps.game.sink", true, &channels);
		fixture_node(&mut graph, 2, "game-one", false, &channels);
		fixture_node(&mut graph, 3, "game-two", false, &channels[..2]);
		fixture_node(&mut graph, 4, "amps.listen.game.input", true, &channels);
		fixture_node(&mut graph, 5, "spatial.0000000000001234", true, &channels);
		graph.push(json!({"id":600,"type":"PipeWire:Interface:Port","info":{"props":{"node.id":5,"audio.channel":"FL","port.direction":"out"}}}));
		graph.push(json!({"id":601,"type":"PipeWire:Interface:Port","info":{"props":{"node.id":5,"audio.channel":"FR","port.direction":"out"}}}));
		for object in &mut graph {
			if object["id"] == 2 {
				object["info"]["props"]["wine.spatial.stream"] = "0000000000001234".into();
			}
			if object["id"] == 5 {
				object["info"]["props"]["spatial.stream"] = "0000000000001234".into();
				object["info"]["props"]["spatial.kind"] = "aligned-objects".into();
				object["info"]["props"]["spatial.verified"] = true.into();
			}
		}
		for channel in 0..8 {
			graph.push(json!({"type":"PipeWire:Interface:Link","info":{"output-port-id":200+channel,"input-port-id":100+channel}}));
		}
		for channel in 0..2 {
			graph.push(json!({"type":"PipeWire:Interface:Link","info":{"output-port-id":300+channel,"input-port-id":100+channel}}));
		}
		let original = graph.clone();
		let branches = object_branches(&graph, "game");
		assert_eq!(branches.len(), 1);
		assert!(branches[0].verified);
		let excluded = ports(&graph, &branches[0].source, "out")
			.into_iter()
			.map(|p| p.0)
			.collect();
		let mut links = Links::new();
		ordinary_listening_branches(&graph, "game", &excluded, &mut links);
		assert_eq!(links, BTreeSet::from([(300, 400), (301, 401)]));
		assert_eq!(graph, original);
		// A second stream claiming the same generation must never be replaced.
		fixture_node(&mut graph, 7, "another-stream", false, &channels);
		graph.iter_mut().find(|o| o["id"] == 7).unwrap()["info"]["props"]["wine.spatial.stream"] =
			"0000000000001234".into();
		assert!(object_branches(&graph, "game").is_empty());
	}
	#[test]
	fn filter_does_not_autoconnect_or_create_a_server() {
		let filter = filter_config("/test/deepfilter.so", "deepfilternet3");
		assert_eq!(filter["context.properties"]["core.daemon"], false);
		let args = &filter["context.modules"][4]["args"];
		assert_eq!(args["capture.props"]["node.autoconnect"], false);
		assert_eq!(args["playback.props"]["node.autoconnect"], false);
	}
	#[test]
	fn nvidia_uses_native_afx_and_keeps_the_existing_engine_key() {
		let filter = filter_config("/test/afx.so", "nvidia_afx");
		let args = &filter["context.modules"][4]["args"];
		assert_eq!(
			args["capture.props"]["node.name"],
			"amps.filter.nvidia_afx.input"
		);
		assert_eq!(
			args["filter.graph"]["nodes"][0]["label"],
			"linux_broadcast_bnr2"
		);
		assert_eq!(
			args["filter.graph"]["nodes"][0]["control"]["Intensity"],
			0.5
		);
	}
	#[test]
	fn virtual_buses_cannot_be_selected_as_physical_devices() {
		assert!(!physical(&json!({"node.name":"amps.game"})));
		assert!(!physical(&json!({"node.name":"creator.mic.clean"})));
		assert!(physical(&json!({"node.name":"alsa_output.test"})));
	}
}
