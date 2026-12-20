import hashlib,base64,struct,itertools,sys
SUF=bytes([0x51,0x8d,0x64,0xa6,0x35,0xde,0xd8,0xc1,0xe6,0xb0,0x39,0xb1,0xc3,0xe5,0x52,0x30])
def nid(n):
    d=hashlib.sha1(n.encode()+SUF).digest()[:8][::-1]
    v=int.from_bytes(d,'big')
    a="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-"
    s=''
    bits=v; out=[]
    # 64 bits -> 11 chars of 6 bits (first char uses top bits after left shift by 2)
    v2=v<<2
    for i in range(11):
        out.append(a[(v2>>(66-6*(i+1)))&63])
    return ''.join(out)
assert nid('sceKernelLoadStartModule')=='wzvqT4UqKX8', nid('sceKernelLoadStartModule')
alvo={'kJvjeet+f9I','LqmYZGB-UEQ','CYjfezkWcaE','3iZXcGeRgJk','fBX+DBOwNis','jzKwHzhEBIQ','GmaE0Ew4h4s','cT1vA0DTMcs','OM6SXhDZdiU','ru9qkt9UCLQ','TYiIrKTzQ8s','rMJnXXj6GIo','3xRoVp7fPPY','mtLIcm9hwFM'}
pre=['sceResourceArbitrator','sceResArbitrator','sceResourceArbiter','sceArbitrator','sceRA','sceResourceArbitratorClient','sceRsrcArbitrator','sceResourceArbitration','sceSystemResourceArbitrator','sceResArb','sceResourceArbitor','sceResourceArbitrater','sceShellResourceArbitrator','sceVshResourceArbitrator','sceResourceManager','sceResourceArbitratorIpc','sceArbitratorIpc','sceResourceArbitratorLib']
fun=['IsExecutable','ChangeState','SetCallback','ClearCallback','GetEventData','HeartBeat','Heartbeat','SetConfirmDialogResult','CheckEvent','GetBlockingFeatureIdList','GetFeatureIdList','PostTelemetry','SendDebugFunction','Initialize','Init','Terminate','Finalize','HasState','IsStateIncluded','ContainsState','StateContains','IsState','CheckState','FindState','IncludesState','IsContainState','GetState','RequestState','Request','Release','RegisterCallback','UnregisterCallback','AddCallback','RemoveCallback','DeleteCallback','SetEventCallback','ClearEventCallback','GetFeatureList','GetBlockingFeatureList','GetRunningFeatureIdList','GetExecutingFeatureIdList','IsRunning','IsBlocked','GetStateList','StateListHasState','StateDataHasState','HasStateInStateData','IsStateInEventData','EventDataHasState','CheckStateInEventData','GetFeatureState','SetState','ChangeFeatureState','SendHeartBeat','Connect','Disconnect','Open','Close','Create','Destroy','PostTelemetryData','SendTelemetry','SetDebugFunction','DebugFunction','SetConfirmDialog','ConfirmDialogResult','GetVersion','IsFeatureRunning','IsFeatureExecutable','CanExecute','QueryState','GetCurrentState','WaitEvent','PollEvent']
achou={}
for p in pre:
    for f in fun:
        for suf in ['','Ex','2','Internal','Impl','A','Sync','Async']:
            for sep in ['','_']:
                n=p+sep+f+suf
                x=nid(n)
                if x in alvo: achou[x]=n
for k,v in achou.items(): print(k,v)
print(len(achou),'de',len(alvo))
