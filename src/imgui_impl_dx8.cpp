// Dear ImGui renderer backend for Direct3D 8, ported from imgui_impl_dx9.cpp (ImGui 1.93).
// Differences from DX9:
//  - Vertices are pre-transformed (XYZRHW, screen pixels), so no projection matrix is needed.
//  - No scissor test in D3D8: each draw command clips by setting the viewport to its clip rect.
//  - Vertices/indices go through DrawIndexedPrimitiveUP, so there are no D3DPOOL_DEFAULT
//    buffers to lose on device reset. Textures are D3DPOOL_MANAGED for the same reason.
//  - Fixed-function only (SetVertexShader takes an FVF), state saved with a D3D8 state block.
#include "imgui.h"
#include "imgui_internal.h"   // ImMin/ImMax/ImClamp
#include "imgui_impl_dx8.h"
#include "d3d8_msvc.h"
#include <string.h>

struct CUSTOMVERTEX
{
    float    pos[4];   // x, y, z, rhw
    D3DCOLOR col;
    float    uv[2];
};
#define D3DFVF_CUSTOMVERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define IMGUI_COL_TO_DX_ARGB(_COL) (((_COL) & 0xFF00FF00) | (((_COL) & 0xFF0000) >> 16) | (((_COL) & 0xFF) << 16))

struct ImGui_ImplDX8_Data
{
    IDirect3DDevice8*     Device = nullptr;
    ImVector<CUSTOMVERTEX> Vtx;
};

static ImGui_ImplDX8_Data* GetBD()
{
    return ImGui::GetCurrentContext() ? (ImGui_ImplDX8_Data*)ImGui::GetIO().BackendRendererUserData : nullptr;
}

static void SetupRenderState(IDirect3DDevice8* dev)
{
    D3DMATRIX ident = { { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 } };
    dev->SetPixelShader(0);
    dev->SetVertexShader(D3DFVF_CUSTOMVERTEX);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_RANGEFOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPING, TRUE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    dev->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetTransform(D3DTS_WORLD, &ident);
    dev->SetTransform(D3DTS_VIEW, &ident);
}

static void UpdateTexture(ImTextureData* tex)
{
    ImGui_ImplDX8_Data* bd = GetBD();
    if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates)
    {
        IDirect3DTexture8* dx_tex = (IDirect3DTexture8*)(intptr_t)tex->TexID;
        if (tex->Status == ImTextureStatus_WantCreate)
        {
            IM_ASSERT(tex->Format == ImTextureFormat_RGBA32);
            dx_tex = nullptr;
            if (bd->Device->CreateTexture(tex->Width, tex->Height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &dx_tex) < 0)
                return;
        }
        // Simplest correct path: re-upload the whole texture (font atlas updates are rare).
        D3DLOCKED_RECT lr;
        if (dx_tex->LockRect(0, &lr, nullptr, 0) == D3D_OK)
        {
            for (int y = 0; y < tex->Height; y++)
            {
                const ImU32* src = (const ImU32*)tex->GetPixelsAt(0, y);
                ImU32* dst = (ImU32*)((unsigned char*)lr.pBits + lr.Pitch * y);
                for (int x = 0; x < tex->Width; x++)
                    dst[x] = IMGUI_COL_TO_DX_ARGB(src[x]);
            }
            dx_tex->UnlockRect(0);
        }
        tex->SetTexID((ImTextureID)(intptr_t)dx_tex);
        tex->SetStatus(ImTextureStatus_OK);
    }
    else if (tex->Status == ImTextureStatus_WantDestroy)
    {
        if (IDirect3DTexture8* dx_tex = (IDirect3DTexture8*)(intptr_t)tex->TexID)
            dx_tex->Release();
        tex->SetTexID(ImTextureID_Invalid);
        tex->SetStatus(ImTextureStatus_Destroyed);
    }
}

void ImGui_ImplDX8_RenderDrawData(ImDrawData* draw_data)
{
    if (draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f)
        return;
    ImGui_ImplDX8_Data* bd = GetBD();
    IDirect3DDevice8* dev = bd->Device;

    if (draw_data->Textures != nullptr)
        for (ImTextureData* tex : *draw_data->Textures)
            if (tex->Status != ImTextureStatus_OK)
                UpdateTexture(tex);

    // Back up state. Transforms, viewport, streams and indices are saved explicitly.
    DWORD state_block = 0;
    if (dev->CreateStateBlock(D3DSBT_ALL, &state_block) < 0)
        return;
    D3DMATRIX last_world, last_view, last_proj;
    D3DVIEWPORT8 last_vp;
    dev->GetTransform(D3DTS_WORLD, &last_world);
    dev->GetTransform(D3DTS_VIEW, &last_view);
    dev->GetTransform(D3DTS_PROJECTION, &last_proj);
    dev->GetViewport(&last_vp);
    IDirect3DVertexBuffer8* last_vb = nullptr; UINT last_stride = 0;
    IDirect3DIndexBuffer8* last_ib = nullptr; UINT last_base = 0;
    dev->GetStreamSource(0, &last_vb, &last_stride);
    dev->GetIndices(&last_ib, &last_base);

    SetupRenderState(dev);

    const ImVec2 off = draw_data->DisplayPos;
    for (const ImDrawList* dl : draw_data->CmdLists)
    {
        // Convert this list's vertices once (RGBA -> ARGB).
        bd->Vtx.resize(dl->VtxBuffer.Size);
        for (int i = 0; i < dl->VtxBuffer.Size; i++)
        {
            const ImDrawVert& s = dl->VtxBuffer.Data[i];
            CUSTOMVERTEX& d = bd->Vtx.Data[i];
            d.pos[0] = s.pos.x - off.x - 0.5f;   // D3D8/9 pixel centres are at integers
            d.pos[1] = s.pos.y - off.y - 0.5f;
            d.pos[2] = 0.0f; d.pos[3] = 1.0f;
            d.col = IMGUI_COL_TO_DX_ARGB(s.col);
            d.uv[0] = s.uv.x; d.uv[1] = s.uv.y;
        }
        for (const ImDrawCmd& cmd : dl->CmdBuffer)
        {
            if (cmd.UserCallback != nullptr)
            {
                if (cmd.UserCallback == ImDrawCallback_ResetRenderState)
                    SetupRenderState(dev);
                else
                    cmd.UserCallback(dl, &cmd);
                continue;
            }
            float x0 = ImMax(cmd.ClipRect.x - off.x, 0.0f), y0 = ImMax(cmd.ClipRect.y - off.y, 0.0f);
            float x1 = ImMin(cmd.ClipRect.z - off.x, draw_data->DisplaySize.x);
            float y1 = ImMin(cmd.ClipRect.w - off.y, draw_data->DisplaySize.y);
            if (x1 <= x0 || y1 <= y0)
                continue;
            D3DVIEWPORT8 vp = { (DWORD)x0, (DWORD)y0, (DWORD)(x1 - x0), (DWORD)(y1 - y0), 0.0f, 1.0f };
            if (vp.Width == 0 || vp.Height == 0)
                continue;
            dev->SetViewport(&vp);
            dev->SetTexture(0, (IDirect3DTexture8*)(intptr_t)cmd.GetTexID());
            dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, (UINT)(dl->VtxBuffer.Size - cmd.VtxOffset),
                cmd.ElemCount / 3, dl->IdxBuffer.Data + cmd.IdxOffset,
                sizeof(ImDrawIdx) == 2 ? D3DFMT_INDEX16 : D3DFMT_INDEX32,
                bd->Vtx.Data + cmd.VtxOffset, sizeof(CUSTOMVERTEX));
        }
    }

    // Restore.
    dev->SetTexture(0, nullptr);
    dev->ApplyStateBlock(state_block);
    dev->DeleteStateBlock(state_block);
    dev->SetTransform(D3DTS_WORLD, &last_world);
    dev->SetTransform(D3DTS_VIEW, &last_view);
    dev->SetTransform(D3DTS_PROJECTION, &last_proj);
    dev->SetViewport(&last_vp);
    dev->SetStreamSource(0, last_vb, last_stride);
    dev->SetIndices(last_ib, last_base);
    if (last_vb) last_vb->Release();
    if (last_ib) last_ib->Release();
}

void ImGui_ImplDX8_InvalidateDeviceObjects()
{
    // Managed textures and UP draws survive Reset; nothing to release.
}

void ImGui_ImplDX8_NewFrame() {}

bool ImGui_ImplDX8_Init(IDirect3DDevice8* device)
{
    ImGuiIO& io = ImGui::GetIO();
    IMGUI_CHECKVERSION();
    ImGui_ImplDX8_Data* bd = IM_NEW(ImGui_ImplDX8_Data)();
    io.BackendRendererUserData = (void*)bd;
    io.BackendRendererName = "imgui_impl_dx8";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
    ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    pio.Renderer_TextureMaxWidth = pio.Renderer_TextureMaxHeight = 2048;
    bd->Device = device;
    bd->Device->AddRef();
    return true;
}

void ImGui_ImplDX8_Shutdown()
{
    ImGui_ImplDX8_Data* bd = GetBD();
    if (!bd) return;
    ImGuiIO& io = ImGui::GetIO();
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
        if (tex->RefCount == 1) { tex->SetStatus(ImTextureStatus_WantDestroy); UpdateTexture(tex); }
    if (bd->Device) bd->Device->Release();
    io.BackendRendererName = nullptr;
    io.BackendRendererUserData = nullptr;
    io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
    ImGui::GetPlatformIO().ClearRendererHandlers();
    IM_DELETE(bd);
}
