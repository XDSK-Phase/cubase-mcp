"""Short sample-rate changes without loading a full signal-processing stack.

The filter is the centered, unit-DC, 10-zero-crossing Kaiser (beta=5) low
pass of the normal polyphase converter. Constant padding, sampling phase and
ceil-rounded output length are identical. No intermediate file or gain stage.
"""
from functools import lru_cache


def fits(frames, up, down):
    # Keep this vectorized kernel for small sample files. The existing
    # streaming/import policy and general converter handle everything else.
    return (0 < frames <= 262144 and frames*up <= 262144*down
            and 0 < up <= 2048 and 0 < down <= min(2048, 16*up))


@lru_cache(maxsize=8)
def _filter(up, down):
    import numpy as np
    width=max(up,down)
    center=10*width
    tau=np.arange(-center,center+1,dtype=np.float64)
    cutoff=1.0/width
    h=cutoff*np.sinc(cutoff*tau)*np.kaiser(2*center+1,5.0)
    h/=np.sum(h)
    h*=up
    taps=(len(h)+up-1)//up
    # Each column contains the weights of one phase, oldest sample first.
    bank=np.pad(h,(0,taps*up-len(h))).reshape(taps,up)[::-1].copy()
    bank.flags.writeable=False
    return center,bank


def polyphase(samples, up, down, axis=0):
    import numpy as np
    # Internal WAV decoder always supplies a float64 matrix, frames first.
    if axis!=0 or samples.ndim!=2 or not fits(len(samples),up,down):
        raise ValueError("Unexpected sample dimensions for the short WAV converter.")
    center,bank=_filter(up,down)
    taps=len(bank)
    count=(len(samples)*up+down-1)//down
    y=np.zeros((count,samples.shape[1]),dtype=np.float64)
    padded=np.pad(samples,((taps,taps),(0,0)))
    # Evaluate h[center + output*down - input*up] directly. Never create an
    # upsampled signal. Limit indexing temporaries to a small block.
    for start in range(0,count,8192):
        stop=min(count,start+8192)
        t=np.arange(start,stop,dtype=np.int64)*down+center
        offset,phase=np.divmod(t,up)
        offset+=1
        out=y[start:stop]
        for i in range(taps):
            out+=padded[offset+i]*bank[i,phase,None]
    return y
