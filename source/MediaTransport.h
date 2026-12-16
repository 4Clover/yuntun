#pragma once
// Only address the selected media session; no global keys or shortcut assumptions.
void RunMediaCommands(const std::vector<int>& commands,const Session& selected,const std::shared_ptr<Shared>& shared){
    for(int command:commands){
        if(WaitForSingleObject(shared->stop,0)==WAIT_OBJECT_0)return;
        bool success=false;
        try {
            if(selected){
                if(command==1)success=Await(selected.TrySkipPreviousAsync(),shared);
                else if(command==2)success=Await(selected.TryTogglePlayPauseAsync(),shared);
                else if(command==3)success=Await(selected.TrySkipNextAsync(),shared);
                else if(command==4){
                    auto status=selected.GetPlaybackInfo().PlaybackStatus();
                    std::lock_guard<std::mutex> lock(shared->mutex);
                    if(shared->hwnd)PostMessageW(shared->hwnd,WM_PLAYBACK,status==GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing?2:1,0);
                    success=true;
                }
            }
        }catch(...){}
        if(command!=4){std::lock_guard<std::mutex> lock(shared->mutex);if(shared->hwnd)PostMessageW(shared->hwnd,WM_MEDIA_RESULT,WPARAM(command),!selected?2:success?1:0);}
    }
}
