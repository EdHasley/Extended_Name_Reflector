//
//  cpacketstream.cpp
//  xlxd
//
//  Created by Jean-Luc Deltombe (LX3JL) on 06/11/2015.
//  Copyright © 2015 Jean-Luc Deltombe (LX3JL). All rights reserved.
//
// ----------------------------------------------------------------------------
//    This file is part of xlxd.
//
//    xlxd is free software: you can redistribute it and/or modify
//    it under the terms of the GNU General Public License as published by
//    the Free Software Foundation, either version 3 of the License, or
//    (at your option) any later version.
//
//    xlxd is distributed in the hope that it will be useful,
//    but WITHOUT ANY WARRANTY; without even the implied warranty of
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//    GNU General Public License for more details.
//
//    You should have received a copy of the GNU General Public License
//    along with Foobar.  If not, see <http://www.gnu.org/licenses/>. 
// ----------------------------------------------------------------------------

#include "main.h"
#include "cpacketstream.h"
#ifdef XLXD_SOFTWARE_AMBE
#include "cdvframepacket.h"
#include <new>
#endif

////////////////////////////////////////////////////////////////////////////////////////
// constructor

CPacketStream::CPacketStream()
{
    m_bOpen = false;
    m_uiStreamId = 0;
    m_uiPacketCntr = 0;
    m_OwnerClient = NULL;
    m_CodecStream = NULL;
}

////////////////////////////////////////////////////////////////////////////////////////
// open / close

bool CPacketStream::Open(const CDvHeaderPacket &DvHeader, CClient *client)
{
    bool ok = false;
    
    // not already open?
    if ( !m_bOpen )
    {
#ifdef XLXD_SOFTWARE_AMBE
        // Allocate the codec before publishing an open stream. Rev2 XLX
        // peers already carry both frame formats and use CODEC_NONE.
        const int codec = client->GetCodec();
        m_SoftwareFailed = false;
        m_HaveInputSequence = false;
        m_NextInputSequence = 0;
        m_SoftwareInputCodec=codec;
        m_NativeCodec=CODEC_NONE;
        if(codec == CODEC_AMBEPLUS || codec == CODEC_AMBE2PLUS) {
            if(m_SoftwareLease.Acquire(DvHeader.GetRpt2Module())) {
                m_SoftwareAmbe.reset(new(std::nothrow) CSoftwareAmbe(static_cast<CSoftwareAmbe::Codec>(codec)));
                if(!m_SoftwareAmbe || !m_SoftwareAmbe->Ready()) {
                    m_SoftwareAmbe.reset();
                    m_SoftwareLease.Reset();
                }
            }
            // Disabled/capped/allocation failure: preserve native voice.
            if(!m_SoftwareAmbe) m_NativeCodec=codec;
        } else if(codec != CODEC_NONE) {
            return false;
        }
#endif
        // update status
        m_bOpen = true;
        m_uiStreamId = DvHeader.GetStreamId();
        m_uiPacketCntr = 0;
        m_DvHeader = DvHeader;
        m_OwnerClient = client;
        m_LastPacketTime.Now();
#ifndef XLXD_SOFTWARE_AMBE
        m_CodecStream = g_Transcoder.GetStream(this, client->GetCodec());
#endif
        ok = true;
    }
    return ok;
}

void CPacketStream::Close(void)
{
    // update status
    m_bOpen = false;
    m_uiStreamId = 0;
    m_OwnerClient = NULL;
#ifdef XLXD_SOFTWARE_AMBE
    m_SoftwareAmbe.reset();
    m_SoftwareLease.Reset();
    m_SoftwareInputCodec=CODEC_NONE;
    m_NativeCodec=CODEC_NONE;
    m_SoftwareFailed = false;
#else
    g_Transcoder.ReleaseStream(m_CodecStream);
#endif
    m_CodecStream = NULL;
}

////////////////////////////////////////////////////////////////////////////////////////
// push & pop

void CPacketStream::Push(CPacket *Packet)
{
#ifdef XLXD_SOFTWARE_AMBE
    // Preserve missing frame positions instead of compressing the timeline.
    // D-Star has a 21-frame cycle; DMR has six bursts of three frames.
    // A forward gap of at most half the cycle is distinguishable from a
    // late/duplicate packet. Larger gaps are ambiguous, so discard them.
    if (m_SoftwareInputCodec!=CODEC_NONE && Packet->HaveTranscodableAmbe()) {
        unsigned position = 0, cycle = 0;
        if (m_SoftwareInputCodec == CODEC_AMBEPLUS &&
            Packet->GetDmrPacketId() == 0xFF) {
            cycle = 21;
            position = Packet->GetDstarPacketId();
        } else if (m_SoftwareInputCodec == CODEC_AMBE2PLUS &&
                   Packet->GetDstarPacketId() == 0xFF) {
            cycle = 18;
            const unsigned burst = Packet->GetDmrPacketId();
            const unsigned sub = Packet->GetDmrPacketSubid();
            position = (burst < 6 && sub >= 1 && sub <= 3)
                ? burst * 3 + sub - 1 : cycle;
        }
        if (cycle) {
            if (position >= cycle) { delete Packet; return; }
            const unsigned gap = m_HaveInputSequence
                ? (position + cycle - m_NextInputSequence) % cycle
                : position;
            if (m_HaveInputSequence && gap > (cycle - 1) / 2) {
                delete Packet;
                return;
            }
            m_uiPacketCntr += gap;
            m_NextInputSequence = (position + 1) % cycle;
            m_HaveInputSequence = true;
        }
    }
#endif
    // update stream dependent packet data
    m_LastPacketTime.Now();
    Packet->UpdatePids(m_uiPacketCntr);
    if (Packet->IsDvFrame()) { m_uiPacketCntr++; }
#ifdef XLXD_SOFTWARE_AMBE
    Packet->SetNativeCodec(m_NativeCodec);
    // Called with the packet-stream mutex held. Synchronous conversion
    // preserves frame/header/end order without a second queue or socket.
    if(m_SoftwareAmbe && Packet->HaveTranscodableAmbe()) {
        auto* frame = static_cast<CDvFramePacket*>(Packet);
        const auto input = m_SoftwareAmbe->Output() == CSoftwareAmbe::DMR ? CODEC_AMBEPLUS : CODEC_AMBE2PLUS;
        uint8 bytes[9];
        if(m_SoftwareFailed || !m_SoftwareAmbe->Convert(frame->GetAmbe(input),9,bytes,9)) {
            if(!m_SoftwareFailed) std::cerr << "Software AMBE stream aborted: " << m_uiStreamId << std::endl;
            m_SoftwareFailed = true;
            delete Packet;
            return;
        }
        frame->SetAmbe(static_cast<uint8>(m_SoftwareAmbe->Output()),bytes);
        if(m_SoftwareAmbe->Output()==CSoftwareAmbe::DStar) {
            uint8 sync[] = {0x55,0x2d,0x16};
            uint8 filler[] = {0x70,0x4f,0x93};
            frame->SetDvData(frame->GetPacketId()%21 == 0 ? sync : filler);
        }
    }
    push(Packet);
    return;
#endif
    // transcoder avaliable ?
    if ( m_CodecStream != NULL )
    {
        // todo: verify no possibilty of double lock here
        m_CodecStream->Lock();
        {
            // transcoder ready & frame need transcoding ?
            if ( m_CodecStream->IsConnected() && Packet->HaveTranscodableAmbe() )
            {
                // yes, push packet to trancoder queue
                // trancoder will push it after transcoding
                // is completed
                m_CodecStream->push(Packet);
            }
            else
            {
                // no, just bypass tarnscoder
                push(Packet);
            }
        }
        m_CodecStream->Unlock();
    }
    else
    {
        // otherwise, push direct push
        push(Packet);
    }
}

bool CPacketStream::IsEmpty(void) const
{
    bool bEmpty = empty();
    
    // also check no packets still in Codec stream's queue
    if ( bEmpty && (m_CodecStream != NULL) )
    {
        bEmpty &= m_CodecStream->IsEmpty();
    }

    // done
    return bEmpty;
}

////////////////////////////////////////////////////////////////////////////////////////
// get

const CIp *CPacketStream::GetOwnerIp(void)
{
    if ( m_OwnerClient != NULL )
    {
        return &(m_OwnerClient->GetIp());
    }
    return NULL;
}

