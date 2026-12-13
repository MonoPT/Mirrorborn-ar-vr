Scriptname MirrorbornMCM extends SKI_ConfigBase

Int[] donorOptions
String[] donorReasons
Int refreshOption = -1
Int revertOption = -1
Int pendingAction = -2 ; -2: none, -1: revert, otherwise donor index
Bool menuOpen = False
Bool refreshing = False

Event OnConfigInit()
    ModName = "Mirrorborn"
EndEvent

Event OnConfigOpen()
    menuOpen = True
    if pendingAction == -2
        RefreshNearby()
    endif
EndEvent

Event OnConfigClose()
    menuOpen = False
EndEvent

Function RefreshNearby()
    if refreshing
        return
    endif
    refreshing = True
    MirrorbornNative.RefreshDonors()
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
    SetCursorFillMode(TOP_TO_BOTTOM)
    AddHeaderOption("Appearance")
    if pendingAction != -2
        AddTextOption("Action queued", "Close the menu to apply", OPTION_FLAG_DISABLED)
        return
    endif
    if MirrorbornNative.HasCopy()
        revertOption = AddTextOption("Revert appearance", "Restore")
    endif
    refreshOption = AddTextOption("Refresh nearby characters", "Refresh")
    AddHeaderOption("Nearby characters")
    if count < 0
        AddTextOption("List unavailable", "Try Refresh", OPTION_FLAG_DISABLED)
        return
    elseif count == 0
        AddTextOption("No loaded characters nearby", "", OPTION_FLAG_DISABLED)
        return
    endif
    Int index = 0
    Bool showedIncompatible = False
    while index < count && index < 40
        String name = MirrorbornNative.DonorName(index)
        String reason = MirrorbornNative.DonorReason(index)
        donorReasons[index] = reason
        if reason == ""
            donorOptions[index] = AddTextOption(name, "Copy")
        else
            if !showedIncompatible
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
    if option == refreshOption
        RefreshNearby()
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
