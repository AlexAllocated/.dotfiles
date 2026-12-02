//! Platform-neutral canvas projection of AMPS-owned routes and processing.
use crate::{GraphSnapshot, PatchConnection};
use serde::Serialize;

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Port {
	pub id: String,
	pub label: String,
	pub direction: &'static str,
	pub editable: bool,
	pub signal: &'static str,
	pub fan_in: bool,
}
#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Node {
	#[serde(skip_serializing_if = "Option::is_none")]
	pub route_source: Option<String>,
	pub id: String,
	pub title: String,
	pub kind: &'static str,
	pub detail: String,
	pub meter: Option<String>,
	pub inputs: Vec<Port>,
	pub outputs: Vec<Port>,
	pub effect: Option<&'static str>,
}
#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Edge {
	pub route_source: Option<String>,
	pub id: String,
	pub source: String,
	pub target: String,
	pub source_handle: String,
	pub target_handle: String,
	pub kind: &'static str,
	pub meter: Option<String>,
	pub label: String,
	pub route_destination: Option<String>,
}
#[derive(Clone, Debug, Serialize)]
pub struct Topology {
	pub nodes: Vec<Node>,
	pub edges: Vec<Edge>,
}
fn port(id: &str, label: &str, direction: &'static str, editable: bool) -> Port {
	Port {
		id: id.into(),
		label: label.into(),
		direction,
		editable,
		signal: "PCM · negotiated stereo/mono",
		fan_in: direction == "input" && editable,
	}
}
fn edge(source: &str, target: &str, kind: &'static str, meter: Option<&str>, label: &str) -> Edge {
	Edge {
		route_source: None,
		id: format!("{kind}:{source}:{target}"),
		source: source.into(),
		target: target.into(),
		source_handle: "out".into(),
		target_handle: "in".into(),
		kind,
		route_destination: None,
		meter: meter.map(Into::into),
		label: label.into(),
	}
}
pub fn project(
	graph: &GraphSnapshot,
	patches: &[PatchConnection],
	runtime: Option<&crate::control::Status>,
) -> Topology {
	let mut nodes = Vec::new();
	let mut edges = Vec::new();
	for (id, title, kind, detail, meter, input, output) in [
		(
			"physical_mic",
			"Main Input",
			"device",
			graph
				.session_input_override
				.as_deref()
				.or(graph.main_input.as_ref().map(|x| x.name.as_str()))
				.unwrap_or("No available microphone"),
			Some("physical-mic"),
			false,
			true,
		),
		(
			"noise_filter",
			"Noise Suppression",
			"processor",
			"Fixed microphone stage · select to adjust",
			Some("processed-mic"),
			true,
			true,
		),
		(
			"main_output",
			"Main Output",
			"device",
			graph
				.session_override
				.as_deref()
				.or(graph.main_output.as_ref().map(|x| x.name.as_str()))
				.unwrap_or("No available output"),
			Some("monitor"),
			true,
			false,
		),
	] {
		nodes.push(Node {
			route_source: None,
			id: id.into(),
			title: title.into(),
			kind,
			detail: detail.into(),
			meter: meter.map(Into::into),
			inputs: if input {
				vec![port("in", "Signal in", "input", id == "main_output")]
			} else {
				vec![]
			},
			outputs: if output {
				vec![port("out", "Signal out", "output", false)]
			} else {
				vec![]
			},
			effect: None,
		});
	}
	nodes.push(Node {
		route_source: None,
		id: "phone".into(),
		title: "Phone Audio".into(),
		kind: "device",
		detail: "Phone receiver".into(),
		meter: Some("phone".into()),
		inputs: vec![],
		outputs: vec![port("out", "Phone audio", "output", true)],
		effect: None,
	});
	for (id, title, meter, detail, effect) in [
		(
			"game",
			"Game",
			"game",
			"Default application playback · VAC 01",
			Some("DTS Headphone:X · Windows endpoint effect"),
		),
		(
			"comms",
			"Comms Audio",
			"comms",
			"Received voice · VAC 02",
			None,
		),
		(
			"music",
			"Media",
			"music",
			"Media playback · VAC 03",
			Some("Dolby Atmos · Windows endpoint effect"),
		),
		(
			"clean_mic",
			"Clean Mic",
			"clean-mic",
			"Pure filtered microphone · VAC 04",
			None,
		),
		(
			"chatgpt",
			"AI Audio",
			"chatgpt",
			"AI playback only · VAC 05",
			None,
		),
		(
			"chatgpt_in",
			"AI Mic",
			"chatgpt-in",
			"AI microphone mix · VAC 06",
			None,
		),
		(
			"comms_send",
			"Comms Mic",
			"comms-send",
			"Outgoing voice mix · VAC 07",
			None,
		),
	] {
		let detail = if graph.platform == "linux" {
			format!(
				"{} · PipeWire",
				detail.split(" · ").next().unwrap_or(detail)
			)
		} else {
			detail.into()
		};
		let effect = if graph.platform == "linux" {
			None
		} else {
			effect
		};
		let source = graph.patch_sources.iter().any(|p| p.id == id);
		let target = graph.patch_destinations.iter().any(|p| p.id == id);
		let mut inputs = if target {
			vec![port("in", "Mix in", "input", true)]
		} else {
			vec![]
		};
		if id == "clean_mic" {
			inputs.push(port("fixed", "Filtered mic", "input", false));
		}
		nodes.push(Node {
			route_source: None,
			id: id.into(),
			title: title.into(),
			kind: if matches!(id, "chatgpt_in" | "comms_send") {
				"mix"
			} else {
				"bus"
			},
			detail,
			meter: Some(meter.into()),
			inputs,
			outputs: if source {
				vec![port("out", "Signal out", "output", true)]
			} else {
				vec![]
			},
			effect,
		});
	}
	let listening = runtime
		.filter(|r| graph.platform == "linux" && r.online)
		.map(|r| &r.listening_state);
	if let Some(states) = listening {
		for (bus, state) in states.iter().filter(|(_, s)| s.available) {
			let id = format!("listen_{bus}");
			nodes.push(Node {
				route_source: Some(bus.clone()),
				id: id.clone(),
				title: format!("{} Listening", if bus == "game" { "Game" } else { "Media" }),
				kind: "processor",
				detail: state.reason.clone(),
				meter: None,
				inputs: vec![port(
					"in",
					if state.branches.is_empty() {
						"Raw bus"
					} else {
						"Conventional sources"
					},
					"input",
					false,
				)],
				outputs: vec![port("out", "Listening only", "output", true)],
				effect: None,
			});
			if !state.split {
				edges.push(edge(
					bus,
					&id,
					"fixed",
					Some(bus),
					"Independent listening branch",
				));
			}
			if !state.branches.is_empty() {
				if let Some(raw) = nodes.iter_mut().find(|n| &n.id == bus) {
					if !raw.inputs.iter().any(|p| p.id == "in") {
						raw.inputs
							.push(port("in", "Capture sources", "input", false));
					}
				}
				for branch in &state.branches {
					if !nodes.iter().any(|n| n.id == branch.source) {
						nodes.push(Node {
							route_source: None,
							id: branch.source.clone(),
							title: branch.title.clone(),
							kind: "source",
							detail: "Application audio stream".into(),
							meter: None,
							inputs: vec![],
							outputs: vec![port("out", "Conventional audio", "output", false)],
							effect: None,
						});
					}
					edges.push(edge(
						&branch.source,
						bus,
						"fixed",
						None,
						"Unprocessed capture",
					));
					if !state.split {
						continue;
					}
					if let Some(filter) = &branch.filter {
						if !nodes.iter().any(|n| &n.id == filter) {
							nodes.push(Node {
								route_source: Some(bus.clone()),
								id: filter.clone(),
								title: if branch.bypass {
									"Headphone audio bypass".into()
								} else {
									format!("{} · Objects", branch.title)
								},
								kind: "processor",
								detail: if branch.bypass {
									"Conventional listening · application override"
								} else if branch.active {
									"Object rendering · measured timing"
								} else {
									"Conventional fallback · awaiting alignment"
								}
								.into(),
								meter: None,
								inputs: vec![port("in", "Conventional reference", "input", false)],
								outputs: vec![port("out", "Listening only", "output", false)],
								effect: None,
							});
						}
						edges.push(edge(
							&branch.source,
							filter,
							"fixed",
							None,
							"Independent listening branch",
						));
						if patches.iter().any(|p| {
							&p.source == bus && matches!(p.destination.as_str(), "monitor" | "main_output")
						}) {
							let output = edge(filter, "main_output", "fixed", None, "Listening only");
							if !edges.iter().any(|e| e.id == output.id) {
								edges.push(output);
							}
						}
					} else {
						edges.push(edge(
							&branch.source,
							&id,
							"fixed",
							None,
							"Conventional listening",
						));
					}
				}
			}
		}
	}
	for patch in patches {
		let mut e = edge(
			&patch.source,
			&patch.destination,
			"patch",
			Some(&patch.source.replace('_', "-")),
			"Unity gain",
		);
		e.route_destination = Some(patch.destination.clone());
		if matches!(patch.destination.as_str(), "monitor" | "main_output")
			&& listening
				.and_then(|s| s.get(&patch.source))
				.is_some_and(|s| s.available)
		{
			e.route_source = Some(patch.source.clone());
			e.source = format!("listen_{}", patch.source);
			e.label = "Listening only".into();
		}
		if patch.destination == "monitor" {
			e.target = "main_output".into();
		}
		e.meter = nodes
			.iter()
			.find(|n| n.id == patch.source)
			.and_then(|n| n.meter.clone());
		edges.push(e);
	}
	for device in runtime
		.map(|r| r.devices.as_slice())
		.unwrap_or(&graph.devices)
	{
		let input = device.direction == crate::devices::Direction::Input;
		let available = if input {
			&graph.input_devices
		} else {
			&graph.output_devices
		};
		let present = available
			.iter()
			.any(|e| e.id.eq_ignore_ascii_case(&device.endpoint_id));
		nodes.push(Node {
			route_source: None,
			id: device.id.clone(),
			title: device.name.clone(),
			kind: "device",
			detail: format!(
				"Pinned {} · {}",
				if input { "input" } else { "output" },
				if present {
					"available"
				} else {
					"disconnected — routes waiting"
				}
			),
			meter: input.then(|| device.id.clone()),
			effect: None,
			inputs: if input {
				vec![]
			} else {
				vec![port("in", "Mix in", "input", true)]
			},
			outputs: if input {
				vec![port("out", "Signal out", "output", true)]
			} else {
				vec![]
			},
		});
	}
	for e in &mut edges {
		if e.kind == "patch" {
			e.meter = nodes
				.iter()
				.find(|n| n.id == e.source)
				.and_then(|n| n.meter.clone());
		}
	}
	edges.push(edge(
		"physical_mic",
		"noise_filter",
		"fixed",
		Some("physical-mic"),
		"Microphone capture",
	));
	let mut mic = edge(
		"noise_filter",
		"clean_mic",
		"fixed",
		Some("processed-mic"),
		"Filtered microphone only",
	);
	mic.target_handle = "fixed".into();
	edges.push(mic);
	if let Some(active) = runtime.filter(|r| r.online && r.applied_revision.is_some()) {
		for node in &mut nodes {
			if node.id == "physical_mic" {
				node.detail = active.input_name.clone();
			}
			if node.id == "main_output" {
				node.detail = active.output_name.clone();
			}
		}
	}
	Topology { nodes, edges }
}

#[cfg(test)]
mod tests {
	use super::*;

	#[test]
	fn canvas_contains_only_owned_routes_devices_and_processing() {
		let mut graph = GraphSnapshot {
			platform: "test",
			engine_online: false,
			routing_ready: false,
			sample_rate: 48000,
			suppression: String::new(),
			suppression_engine: String::new(),
			suppression_enabled: false,
			suppression_intensity: 0,
			suppression_attenuation_limit_db: 0.0,
			main_input: None,
			main_output: None,
			input_devices: vec![],
			output_devices: vec![],
			devices: vec![],
			session_override: None,
			session_input_override: None,
			buses: vec![],
			patch_sources: crate::patch_sources(),
			patch_destinations: crate::patch_destinations(),
			patches: vec![],
			routes: vec![],
			monitor_latency_ms: 0,
			microphone_latency_ms: 0,
		};
		let patches = crate::PatchbayConfig::default().connections;
		let topology = project(&graph, &patches, None);
		assert_eq!(topology.nodes.len(), 11);
		for (id, title, meter) in [
			("music", "Media", "music"),
			("comms", "Comms Audio", "comms"),
			("comms_send", "Comms Mic", "comms-send"),
			("chatgpt", "AI Audio", "chatgpt"),
			("chatgpt_in", "AI Mic", "chatgpt-in"),
		] {
			let node = topology.nodes.iter().find(|n| n.id == id).unwrap();
			assert_eq!(node.title, title);
			assert_eq!(node.meter.as_deref(), Some(meter));
		}
		assert!(topology.nodes.iter().all(|n| n.kind != "external"));
		assert_eq!(topology.edges.len(), patches.len() + 2);
		assert_eq!(
			topology.edges.iter().filter(|e| e.kind == "patch").count(),
			patches.len()
		);
		for e in &topology.edges {
			assert!(matches!(e.kind, "patch" | "fixed"));
			let source = topology.nodes.iter().find(|n| n.id == e.source).unwrap();
			let target = topology.nodes.iter().find(|n| n.id == e.target).unwrap();
			assert!(source.outputs.iter().any(|p| p.id == e.source_handle));
			assert!(target.inputs.iter().any(|p| p.id == e.target_handle));
			assert_eq!(e.meter, source.meter);
		}
		for id in ["chatgpt_in", "comms_send"] {
			let node = topology.nodes.iter().find(|n| n.id == id).unwrap();
			assert!(
				node.outputs.is_empty(),
				"No illustrative external-consumer port"
			);
			assert!(node.inputs.iter().any(|p| p.editable));
		}
		assert!(!topology.nodes.iter().any(|n| n.id == "monitor"));
		let output = topology
			.nodes
			.iter()
			.find(|n| n.id == "main_output")
			.unwrap();
		assert!(output.inputs.iter().any(|p| p.editable));
		for patch in patches.iter().filter(|p| p.destination == "monitor") {
			let wire = topology
				.edges
				.iter()
				.find(|e| e.id == format!("patch:{}:monitor", patch.source))
				.unwrap();
			assert_eq!(wire.target, "main_output");
			assert_eq!(wire.route_destination.as_deref(), Some("monitor"));
		}
		graph.main_output = Some(crate::EndpointSummary {
			id: "replacement-output".into(),
			name: "Other headphones".into(),
			selected: true,
		});
		let switched = project(&graph, &patches, None);
		assert_eq!(
			serde_json::to_value(&topology.edges).unwrap(),
			serde_json::to_value(&switched.edges).unwrap()
		);
		assert_eq!(
			switched
				.nodes
				.iter()
				.find(|n| n.id == "main_output")
				.unwrap()
				.detail,
			"Other headphones"
		);
	}
}
