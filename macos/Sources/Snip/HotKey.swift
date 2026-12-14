import Carbon

@MainActor private var hotKeyHandlers: [UInt32: () -> Void] = [:]
@MainActor private var hotKeyHandlerInstalled = false

/// A system-wide keyboard shortcut (Carbon hot keys need no accessibility permission).
@MainActor
final class HotKey {
    private var ref: EventHotKeyRef?

    init?(id: UInt32, keyCode: Int, modifiers: Int, handler: @escaping () -> Void) {
        hotKeyHandlers[id] = handler
        if !hotKeyHandlerInstalled {
            var spec = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
            InstallEventHandler(GetApplicationEventTarget(), { _, event, _ -> OSStatus in
                var hk = EventHotKeyID()
                GetEventParameter(event, EventParamName(kEventParamDirectObject), EventParamType(typeEventHotKeyID),
                                  nil, MemoryLayout<EventHotKeyID>.size, nil, &hk)
                let id = hk.id
                Task { @MainActor in hotKeyHandlers[id]?() }
                return noErr
            }, 1, &spec, nil, nil)
            hotKeyHandlerInstalled = true
        }
        let status = RegisterEventHotKey(UInt32(keyCode), UInt32(modifiers),
                                         EventHotKeyID(signature: OSType(0x534E_4950), id: id),
                                         GetApplicationEventTarget(), 0, &ref)
        if status != noErr { return nil }
    }
}
