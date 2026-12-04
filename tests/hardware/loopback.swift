// SPDX-License-Identifier: GPL-2.0-only
// macOS loopback test. Connect OUT A to IN A and/or OUT B to IN B with MIDI cables, button IN, then:
//   swiftc -O loopback.swift -o loopback && ./loopback "MIDI 2x2"
// The argument is the start of the device name in Audio MIDI Setup.
import CoreMIDI
import Foundation

func fail(_ text: String) -> Never { print(text); exit(1) }
guard CommandLine.arguments.count == 2 else { fail("usage: loopback <start of device name>") }
let prefix = CommandLine.arguments[1]

func name(_ o: MIDIObjectRef) -> String {
  var s: Unmanaged<CFString>?
  return MIDIObjectGetStringProperty(o, kMIDIPropertyDisplayName, &s) == noErr ? s!.takeRetainedValue() as String : ""
}
let sources = (0..<MIDIGetNumberOfSources()).map(MIDIGetSource).filter { name($0).hasPrefix(prefix) }
let outputs = (0..<MIDIGetNumberOfDestinations()).map(MIDIGetDestination).filter { name($0).hasPrefix(prefix) }
guard !sources.isEmpty, !outputs.isEmpty else { fail("no MIDI device called \(prefix)…") }

var client = MIDIClientRef(), inPort = MIDIPortRef(), outPort = MIDIPortRef()
MIDIClientCreate("loopback" as CFString, nil, nil, &client)
MIDIOutputPortCreate(client, "out" as CFString, &outPort)

let lock = NSLock()
var received = [[UInt8]](repeating: [], count: sources.count)
var firstTime = [UInt64](repeating: 0, count: sources.count)
MIDIInputPortCreateWithBlock(client, "in" as CFString, &inPort) { list, ref in
  let i = Int(bitPattern: ref) - 1
  lock.lock()
  defer { lock.unlock() }
  if firstTime[i] == 0 { firstTime[i] = mach_absolute_time() }
  for p in list.unsafeSequence() {
    let data = UnsafeRawPointer(p).advanced(by: MemoryLayout<MIDIPacket>.offset(of: \MIDIPacket.data)!)
    received[i].append(contentsOf: UnsafeRawBufferPointer(start: data, count: Int(p.pointee.length)))
  }
}
for (i, s) in sources.enumerated() { MIDIPortConnectSource(inPort, s, UnsafeMutableRawPointer(bitPattern: i + 1)) }

func send(_ o: Int, _ bytes: [UInt8]) {
  let size = bytes.count + 100
  let raw = UnsafeMutableRawPointer.allocate(byteCount: size, alignment: 8)
  defer { raw.deallocate() }
  let list = raw.bindMemory(to: MIDIPacketList.self, capacity: 1)
  MIDIPacketListAdd(list, size, MIDIPacketListInit(list), 0, bytes.count, bytes)
  MIDISend(outPort, outputs[o], list)
}
func clear() {
  lock.lock()
  for i in received.indices { received[i] = []; firstTime[i] = 0 }
  lock.unlock()
}
func input(_ i: Int) -> [UInt8] { lock.lock(); defer { lock.unlock() }; return received[i] }

var timebase = mach_timebase_info()
mach_timebase_info(&timebase)
func ms(_ from: UInt64, _ to: UInt64) -> Double {
  Double(to - from) * Double(timebase.numer) / Double(timebase.denom) / 1e6
}

// which output is cabled to which input?
Thread.sleep(forTimeInterval: 0.5)
var route: [Int: Int] = [:]
for o in outputs.indices {
  clear()
  let note: [UInt8] = [0x90, 60, UInt8(100 + o)]
  send(o, note)
  Thread.sleep(forTimeInterval: 0.3)
  if let i = sources.indices.first(where: { input($0) == note }) {
    route[o] = i
    print("\(name(outputs[o])) -> \(name(sources[i]))")
  }
}
if route.isEmpty { fail("no loopback cable found") }

var failed = 0
func run(_ title: String, _ messages: [Int: [[UInt8]]]) {
  clear()
  for (o, list) in messages { Thread.detachNewThread { for m in list { send(o, m) } } }
  var last = -1, quiet = 0
  while quiet < 30 {                       // until 1.5 s of silence
    Thread.sleep(forTimeInterval: 0.05)
    let n = sources.indices.reduce(0) { $0 + input($1).count }
    quiet = n == last ? quiet + 1 : 0
    last = n
  }
  for (o, list) in messages.sorted(by: { $0.key < $1.key }) {
    let want = list.flatMap { $0 }, got = input(route[o]!)
    if want != got { failed += 1 }
    print("\(want == got ? "ok  " : "FAIL") \(title), \(name(outputs[o])): \(got.count) of \(want.count) bytes")
  }
}
func notes(_ o: Int, _ n: Int) -> [[UInt8]] {
  (0..<n).map { (k: Int) -> [UInt8] in
    let status: Int = 0x90 + (k + o) % 16
    let velocity: Int = (k * 7 + o) % 128
    return [UInt8(status), UInt8(k % 128), UInt8(velocity)]
  }
}
func sysex(_ n: Int, _ o: Int) -> [UInt8] {
  var bytes: [UInt8] = [0xF0]
  for k in 0..<n {
    let v: Int = k * 31 + o + k / 128
    bytes.append(UInt8(v % 128))
  }
  return bytes + [0xF7]
}

for o in route.keys.sorted() {
  run("1000 notes", [o: notes(o, 1000)])
  run("short sysex", [o: (0..<20).map { sysex($0, o) }])
  run("10000-byte sysex", [o: [sysex(10000, o)]])
}
if route.count > 1 {
  run("notes on all ports", Dictionary(uniqueKeysWithValues: route.keys.map { ($0, notes($0, 2000)) }))
  run("sysex on all ports", Dictionary(uniqueKeysWithValues: route.keys.map { ($0, [sysex(8000, $0)]) }))
}
for o in route.keys.sorted() {
  var times: [Double] = []
  for k in 0..<400 {
    clear()
    let t = mach_absolute_time()
    send(o, [0x90, UInt8(k % 128), 100])
    Thread.sleep(forTimeInterval: 0.012)
    lock.lock()
    if received[route[o]!].count == 3 { times.append(ms(t, firstTime[route[o]!])) }
    lock.unlock()
  }
  times.sort()
  if times.count < 400 { failed += 1 }
  if !times.isEmpty {
    print(String(format: "%@ %@: %d of 400 notes, round trip %.2f ms typical, %.2f ms worst",
      times.count == 400 ? "ok  " : "FAIL", name(outputs[o]), times.count, times[times.count / 2], times.last!))
  }
}
print(failed == 0 ? "ALL OK" : "\(failed) FAILED")
exit(failed == 0 ? 0 : 1)
