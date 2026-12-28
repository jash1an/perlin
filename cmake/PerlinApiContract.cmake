# Verify the generated declarations required by the client before compiling plugins.
function(perlin_check_api_contract sdk)
    set(types_path "${sdk}/sdk/perlin/gen/abi_types.hpp")
    set(spec_path "${sdk}/sdk/perlin/gen/abi_spec.hpp")
    if(NOT EXISTS "${types_path}" OR NOT EXISTS "${spec_path}")
        message(FATAL_ERROR "Perlin requires the generated perlin-api SDK headers in ${sdk}")
    endif()
    # Reconfigure if an externally selected checkout changes these headers.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${types_path}" "${spec_path}")
    file(READ "${types_path}" types)
    file(READ "${spec_path}" spec)
    set(missing "")
    string(REGEX MATCH "kApiRevision[ \t]*=[ \t]*([0-9]+)" revision "${types}")
    if(NOT revision OR CMAKE_MATCH_1 LESS 23)
        list(APPEND missing "API revision >= 23")
    endif()
    foreach(type IN ITEMS
        ClientSessionInfo
        ClientPackOptions
        ClientContainer
        HeldPacket
        PacketCaptureRequest
        PacketResolveRequest
        AsyncWork
        TerrainMaterial
        MovementTuning
        WidgetPatch
        PluginService
        PluginServiceEntry
        PluginProfile
        ServiceRemoveRequest
        ServiceListRequest
        ServiceListResponse
        PluginProfileEnableRequest
        RuntimeAsset
        RuntimeAssetsReplaceRequest
        RuntimeAssetsListResponse
        AudioVoiceData
        AudioVoiceControl
        AudioVoiceSeekRequest
        AudioVoiceStopRequest
        AudioVoiceListResponse
        AudioMixerGetResponse
        AudioMixerSetRequest
        ScreenReplacement
        EventScreenReplace
        ScreenReplaceListResponse
        VirtualSection
        VirtualChunkRemoveRequest
        LocalActorTransform
        LocalActorVariableSetRequest
        LocalActorVariableRemoveRequest
        HudLayout
        ItemPhysicsData
        HurtColorData
        HudTransform
        HotbarSelectionData
        PostEffectPass
        DynamicLight
        RaycastHit
        BiomeSample
        RegionLightSample
        CameraKeyframe
        AudioDspPreset
        ParticleBurst
        WorldDecal
        EventPluginBusMessage
        BoneTransform
        CustomProjectile
        EventProjectileHit
        BlockVolume
        AtmosphereOverride
        SpatialEmitter
        WorldWaypoint)
        string(REGEX MATCH "struct[ \t]+${type}[ \t]*[{]" declared "${types}")
        if(NOT declared)
            list(APPEND missing "${type}")
        endif()
    endforeach()
    string(REGEX MATCH "enum class[ \t]+ScreenRoute[ \t]*:[ \t]*uint8_t[ \t]*[{]" route "${types}")
    if(NOT route)
        list(APPEND missing "ScreenRoute")
    endif()
    # Check the fixed wire IDs and generated typed op definitions. A bare
    # enum declaration is insufficient for the typed plugin dispatcher.
    foreach(entry IN ITEMS
        "TouchLayoutGet=0x9500"
        "TouchLayoutSet=0x9501"
        "InventoryReceipts=0x9502"
        "RecipeInspect=0x9503"
        "FormValues=0x9504"
        "FormEditField=0x9505"
        "FormSubmit=0x9506"
        "FormPress=0x9507"
        "BookEditState=0x9508"
        "BookPageSet=0x9509"
        "BookSave=0x950A"
        "BookStep=0x950B"
        "FrameTraceRead=0x950C"
        "BenchmarkStart=0x950D"
        "BenchmarkGet=0x950E"
        "LocalWorldStatus=0x950F"
        "LocalWorldPause=0x9510"
        "LocalWorldCommand=0x9511"
        "InstalledPacks=0x9512"
        "PackStackSet=0x9513"
        "ActorClips=0x9514"
        "ActorClipPlay=0x9515"
        "AudioDeviceGet=0x9516"
        "AudioPlaying=0x9517"
        "AudioVoiceFade=0x9518"
        "AudioVoicePause=0x9519"
        "WidgetTreeGet=0x951A"
        "MolangEvaluate=0x951B"
        "GpuLayerOrder=0x951C"
        "GameRuntimeGet=0x9600"
        "FramePolicyGet=0x9601"
        "BenchmarkPresets=0x9602"
        "GpuLayerVisibility=0x9603"
        "GpuHiddenLayers=0x9604"
        "GpuLayerMove=0x9605"
        "PackStackGet=0x9606"
        "ClientBindMany=0x9700"
        "ClientBoundActions=0x9701"
        "WidgetStylesSet=0x9702"
        "WidgetThemeGet=0x9703"
        "BookDraftRead=0x9704"
        "BookSign=0x9705"
        "FormFieldOptions=0x9706"
        "ActorVariablesSet=0x9707"
        "ActorVariablesGet=0x9708"
        "ActorClipStop=0x9709"
        "AudioVoiceInspect=0x970A"
        "AudioListenerGet=0x970B"
        "RecipeInventoryMatch=0x970C"
        "UpdateStatusGet=0x970D"
        "UpdateChoicesGet=0x970E"
        "GpuFrameTrace=0x970F"
        "SceneStateGet=0x9710"
        "RuntimeAssetsPatch=0x9711"
        "RuntimeAssetRead=0x9712"
        "WorldClockGet=0x9713"
        "ClientAlternatesGet=0x9800"
        "ClientAlternatesSet=0x9801"
        "ClientMapList=0x9802"
        "ClientMapRegion=0x9803"
        "ActorWatchSet=0x9804"
        "ActorWatchGet=0x9805"
        "MixerMonitorRead=0x9806"
        "ClientEventTrace=0x9807"
        "FormFocus=0x9808"
        "FormFieldText=0x9809"
        "BookDraftReplace=0x980A"
        "ClientPackExport=0x980B"
        "ClientSessionGet=0x9400"
        "ClientWaypoints=0x9401"
        "ClientCommandResult=0x9402"
        "ClientMapRead=0x9403"
        "ClientMapRequest=0x9404"
        "ClientChunkStatus=0x9405"
        "ClientHeldState=0x9406"
        "ClientContainerGet=0x9407"
        "ClientRecipes=0x9408"
        "ClientCreativeList=0x9409"
        "ClientFillRecipe=0x940A"
        "ClientHotbarKey=0x940B"
        "ClientSwapOffhand=0x940C"
        "ClientSpread=0x940D"
        "ClientDropSlot=0x940E"
        "ClientDropCursor=0x940F"
        "ClientOpenMount=0x9410"
        "ClientCreativeClone=0x9411"
        "ClientCreativeTake=0x9412"
        "ClientReleaseItem=0x9413"
        "ClientLeaveVehicle=0x9414"
        "ClientStopSleeping=0x9415"
        "ClientPickBlock=0x9416"
        "ClientPickEntity=0x9417"
        "ClientOpenHeldBook=0x9418"
        "ClientSignWrite=0x9419"
        "ClientBindings=0x941A"
        "ClientBind=0x941B"
        "ClientEmotes=0x941C"
        "ClientEmotePlay=0x941D"
        "ClientEmoteAssign=0x941E"
        "ClientAnimationGet=0x941F"
        "ClientPackOptionsGet=0x9420"
        "ClientSubpackSet=0x9421"
        "ClientPackFieldSet=0x9422"
        "ClientPackReset=0x9423"
        "ClientFormGet=0x9424"
        "ClientFormChoose=0x9425"
        "ClientBookGet=0x9426"
        "PacketCapture=0x0F53"
        "PacketPeek=0x0F54"
        "PacketResolve=0x0F55"
        "AsyncFramesSet=0x9100"
        "TerrainMaterialsSet=0x9200"
        "ServicePublish=0x8200"
        "ServiceRemove=0x8201"
        "ServiceList=0x8202"
        "PluginProfileGet=0x8203"
        "PluginProfileReset=0x8204"
        "PluginReloadSelf=0x8205"
        "PluginProfileEnable=0x8206"
        "RuntimeAssetsReplace=0x8210"
        "RuntimeAssetsList=0x8211"
        "AudioVoiceStart=0x8220"
        "AudioVoiceUpdate=0x8221"
        "AudioVoiceSeek=0x8222"
        "AudioVoiceStop=0x8223"
        "AudioVoiceList=0x8224"
        "AudioMixerGet=0x8225"
        "AudioMixerSet=0x8226"
        "ScreenReplace=0x8230"
        "ScreenReplaceList=0x8231"
        "ScreenCloseCustom=0x8232"
        "VirtualSectionSet=0x8240"
        "VirtualChunkRemove=0x8241"
        "LocalActorMove=0x8250"
        "LocalActorVariableSet=0x8251"
        "LocalActorVariableRemove=0x8252"
        "PostEffectGet=0x8260"
        "PostEffectAvailable=0x8261"
        "HudLayoutGet=0x9203"
        "ItemPhysicsOverride=0x10B6"
        "HurtColorOverride=0x10B7"
        "HudElementTransform=0x10B8"
        "HotbarSelectionOverride=0x10B9"
        "PostEffectSet=0x9900"
        "PostEffectRemove=0x9901"
        "PostEffectList=0x9902"
        "DynamicLightSet=0x9903"
        "DynamicLightRemove=0x9904"
        "DynamicLightClear=0x9905"
        "ClientRaycast=0x9906"
        "ClientBiomeGet=0x9907"
        "ClientLightSample=0x9908"
        "CameraPathPlay=0x9909"
        "CameraPathStop=0x990A"
        "CameraShake=0x990B"
        "AudioDspSet=0x990C"
        "AudioDspClear=0x990D"
        "ParticleBurstSpawn=0x990E"
        "WorldDecalSet=0x990F"
        "WorldDecalRemove=0x9910"
        "PluginBusPublish=0x9911"
        "PluginBusSubscribe=0x9912"
        "ActorBoneOverrideSet=0x9A00"
        "ActorBoneOverrideClear=0x9A01"
        "ActorTintSet=0x9A02"
        "ActorScaleSet=0x9A03"
        "ServerCustomProjectileSpawn=0x9A04"
        "ServerCustomProjectileRemove=0x9A05"
        "ServerVolumeFill=0x9A06"
        "ServerVolumeCopy=0x9A07"
        "ServerVolumePaste=0x9A08"
        "ServerVolumeUndo=0x9A09"
        "ClientAtmosphereSet=0x9A0A"
        "ClientAtmosphereClear=0x9A0B"
        "AudioEmitterSet=0x9A0C"
        "AudioEmitterRemove=0x9A0D"
        "ClientWaypointSet=0x9A0E"
        "ClientWaypointRemove=0x9A0F"
        "ClientWaypointClear=0x9A10")
        string(REPLACE "=" ";" fields "${entry}")
        list(GET fields 0 name)
        list(GET fields 1 id)
        string(REGEX MATCH "${name}[ \t]*=[ \t]*${id}[ \t]*," opcode "${spec}")
        string(FIND "${spec}" "struct OpSpec<Op::${name}>" typed)
        if(NOT opcode OR typed EQUAL -1)
            list(APPEND missing "Op::${name} (${id})")
        endif()
    endforeach()
    string(REGEX MATCH "ScreenReplaceFrame[ \t]*=[ \t]*80[ \t]*," screen_event "${spec}")
    string(FIND "${spec}" "struct EventSpec<Event::ScreenReplaceFrame>" typed_event)
    if(NOT screen_event OR typed_event EQUAL -1)
        list(APPEND missing "Event::ScreenReplaceFrame (80)")
    endif()
    string(REGEX MATCH "PluginBusMessage[ \t]*=[ \t]*119[ \t]*," bus_event "${spec}")
    string(FIND "${spec}" "struct EventSpec<Event::PluginBusMessage>" typed_bus_event)
    if(NOT bus_event OR typed_bus_event EQUAL -1)
        list(APPEND missing "Event::PluginBusMessage (119)")
    endif()
    string(REGEX MATCH "ProjectileHit[ \t]*=[ \t]*120[ \t]*," proj_event "${spec}")
    string(FIND "${spec}" "struct EventSpec<Event::ProjectileHit>" typed_proj_event)
    if(NOT proj_event OR typed_proj_event EQUAL -1)
        list(APPEND missing "Event::ProjectileHit (120)")
    endif()
    if(missing)
        list(JOIN missing ", " details)
        message(FATAL_ERROR
            "Perlin API SDK is incomplete or incompatible: ${details}. "
            "Update perlin-api to the complete revision-21 SDK, "
            "or select a compatible checkout using PERLIN_API_SOURCE_DIR / PERLIN_API_TAG. "
            "The generated SDK at ${sdk} cannot compile this client.")
    endif()
endfunction()
