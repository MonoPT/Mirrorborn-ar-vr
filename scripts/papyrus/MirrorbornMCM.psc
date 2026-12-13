Scriptname MirrorbornMCM extends SKI_ConfigBase

Int[] donorOptions
String[] donorReasons
Int refreshOption = -1
Int revertOption = -1
Int pendingAction = -2 ; -2: none, -1: revert, otherwise donor index
Bool menuOpen = False
Bool refreshing = False
Bool searchAll = False
Bool showRecent = False
Int recentOption = -1
String query = ""
Int modeOption = -1
Int searchOption = -1
Int searchRequest = 0
Int clearOption = -1

Event OnConfigInit()
    ModName = "Mirrorborn"
EndEvent

Event OnConfigOpen()
    menuOpen = True
    if pendingAction == -2
        RefreshList()
    endif
EndEvent

Event OnConfigClose()
    menuOpen = False
    searchRequest += 1
EndEvent

Function RefreshList()
    if refreshing
        return
    endif
    refreshing = True
    if showRecent
        MirrorbornNative.RefreshRecent()
    elseif searchAll
        MirrorbornNative.SearchDonors(query)
    else
        MirrorbornNative.RefreshDonors()
    endif
    Int attempts = 0
    while menuOpen && MirrorbornNative.DonorCount() < 0 && attempts < 20
        Utility.WaitMenuMode(0.1)
        attempts += 1
    endwhile
    refreshing = False
    if menuOpen
        ForcePageReset()
    endif
EndFunction

Event OnPageReset(String page)
    Int count = MirrorbornNative.DonorCount()
    donorOptions = new Int[40]
    donorReasons = new String[40]
    revertOption = -1
    refreshOption = -1
    modeOption = -1
    recentOption = -1
    searchOption = -1
    clearOption = -1
    SetCursorFillMode(TOP_TO_BOTTOM)
    AddHeaderOption("Appearance")
    if pendingAction != -2
        AddTextOption("Action queued", "Close the menu to apply", OPTION_FLAG_DISABLED)
        return
    endif
    if MirrorbornNative.HasCopy()
        revertOption = AddTextOption("Revert appearance", "Restore")
    endif
    if showRecent
        modeOption = AddTextOption("Show nearby characters", "Switch")
        AddHeaderOption("Recent presets")
    elseif searchAll
        recentOption = AddTextOption("Recent presets", "Show")
        modeOption = AddTextOption("Show nearby characters", "Switch")
        if !MirrorbornNative.IsVR()
            searchOption = AddInputOption("Search by name", query, OPTION_FLAG_NONE)
        elseif SKSE.GetPluginVersion("VRKeyboard") >= 0
            if query == ""
                searchOption = AddTextOption("Search by name", "Enter name")
            else
                searchOption = AddTextOption("Search by name", query)

            endif
        else
            AddTextOption("Search by name", "Requires VR Keyboard", OPTION_FLAG_DISABLED)
        endif
        if query != ""
            clearOption = AddTextOption("Clear search", "Clear")
        endif
        AddHeaderOption("Search all NPCs")
        if StringUtil.GetLength(query) < 2
            AddTextOption("Enter at least two characters", "", OPTION_FLAG_DISABLED)
            return
        endif
    else
        recentOption = AddTextOption("Recent presets", "Show")
        modeOption = AddTextOption("Search all NPCs by name", "Switch")
        refreshOption = AddTextOption("Refresh nearby characters", "Refresh")
        AddHeaderOption("Nearby characters")
    endif
    if count < 0
        AddTextOption("List unavailable", "Try Refresh", OPTION_FLAG_DISABLED)
        return
    elseif count == 0
        if showRecent
            AddTextOption("No recent presets", "", OPTION_FLAG_DISABLED)
        elseif searchAll
            AddTextOption("No matching NPC records", "", OPTION_FLAG_DISABLED)
        else
            AddTextOption("No loaded characters nearby", "", OPTION_FLAG_DISABLED)
        endif
        return
    endif
    Int index = 0
    Bool showedIncompatible = False
    while index < count && index < 40
        String name = MirrorbornNative.DonorName(index)
        String reason = MirrorbornNative.DonorReason(index)
        donorReasons[index] = reason
        if reason == ""
            if searchAll || showRecent
                donorOptions[index] = AddTextOption(name, MirrorbornNative.DonorPlugin(index))
            else
                donorOptions[index] = AddTextOption(name, "Copy")
            endif
        else
            if !showedIncompatible && !showRecent
                AddHeaderOption("Incompatible")
                showedIncompatible = True
            endif
            donorOptions[index] = AddTextOption(name, "", OPTION_FLAG_DISABLED)
        endif
        index += 1
    endwhile
EndEvent

Event OnOptionSelect(Int option)
    if pendingAction != -2 || refreshing
        return
    endif
    if option == recentOption
        showRecent = True
        RefreshList()
        return
    elseif option == modeOption
        if showRecent
            showRecent = False
            searchAll = False
        else
            searchAll = !searchAll
        endif
        RefreshList()
        return
    elseif option == searchOption && MirrorbornNative.IsVR()
        OpenNameSearch()
        return
    elseif option == clearOption
        searchRequest += 1
        query = ""
        RefreshList()
        return
    elseif option == refreshOption
        RefreshList()
        return
    elseif option == revertOption
        pendingAction = -1
    else
        Int index = 0
        Int count = MirrorbornNative.DonorCount()
        while index < count && index < 40 && pendingAction == -2
            if donorOptions[index] == option && donorReasons[index] == ""
                pendingAction = index
            endif
            index += 1
        endwhile
    endif
    if pendingAction != -2
        RegisterForSingleUpdate(0.1)
        ForcePageReset()
    endif
EndEvent

Event OnOptionInputOpen(Int option)
    if option == searchOption
        SetInputDialogStartText(query)
    endif
EndEvent

Event OnOptionInputAccept(Int option, String entered)
    if option == searchOption && !refreshing && pendingAction == -2
        query = entered
        RefreshList()
    endif
EndEvent

Function OpenNameSearch()
    if SKSE.GetPluginVersion("VRKeyboard") < 0 || !VRKeyboard.OpenKeyboard(query)
        Debug.Notification("Mirrorborn: Could not open VR Keyboard.")
        return
    endif
    searchRequest += 1
    Int request = searchRequest
    Int polls = 0
    ; Empty results can mean the keyboard is still open or was canceled.
    while menuOpen && searchAll && !showRecent && searchRequest == request && polls < 600
        String entered = VRKeyboard.PollForFinishedKeyboardEntry()
        if entered != ""
            query = entered
            RefreshList()
            return
        endif
        Utility.WaitMenuMode(0.25)
        polls += 1
    endwhile
EndFunction

Event OnUpdate()
    if pendingAction == -2
        return
    endif
    if menuOpen || Utility.IsInMenuMode()
        RegisterForSingleUpdate(0.1)
        return
    endif
    Int action = pendingAction
    pendingAction = -2
    if action == -1
        MirrorbornNative.Revert()
    elseif !MirrorbornNative.SelectDonor(action)
        Debug.Notification("Mirrorborn: the selected character is unavailable.")
    endif
EndEvent
