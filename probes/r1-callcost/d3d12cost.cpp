/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * What a D3D12 game's queue calls cost under vkd3d-proton: a Windows program,
 * for Wine on RenkuOS or on Linux.
 *
 *   wine d3d12cost.exe [seconds per test, default 3] [test ...]
 *
 * Each test repeats one kind of work, waits for the card once per round, and
 * says how long a round took. threadtimes, run beside it, says what the
 * threads (vkd3d_queue above all) did meanwhile.
 *
 *   signal    64 Signal calls
 *   execute   16 ExecuteCommandLists of 1 list each
 *   lists     1 ExecuteCommandLists of 64 lists
 *   queues    16 submissions passed to and fro between two queues
 *   tiles     UpdateTileMappings, 16 calls of 1 tile
 *   present   clear and present a 1920x1080 window, with no wait for vsync
 */
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LISTS 64
#define TILES 256

static ID3D12Device *device;
static ID3D12CommandQueue *queue, *compute;
static ID3D12CommandAllocator *allocator, *compute_allocator;
static ID3D12GraphicsCommandList *lists[LISTS], *compute_list;
static ID3D12Fence *fence, *other;
static UINT64 value;
static HANDLE event;
static LARGE_INTEGER frequency;

static void
need(HRESULT hr, const char *what)
{
	if (SUCCEEDED(hr))
		return;
	printf("%s: %#lx\n", what, (unsigned long)hr);
	exit(1);
}
#define NEED(call) need(call, #call)

static double
now_us(void)
{
	LARGE_INTEGER t;

	QueryPerformanceCounter(&t);
	return t.QuadPart * 1e6 / frequency.QuadPart;
}

static void
wait_card(void)
{
	NEED(queue->Signal(fence, ++value));
	if (fence->GetCompletedValue() < value) {
		NEED(fence->SetEventOnCompletion(value, event));
		if (WaitForSingleObject(event, 10000) != WAIT_OBJECT_0) {
			printf("the card did not finish in 10 s\n");
			exit(1);
		}
	}
}

/* ---- The tests' rounds ------------------------------------------------- */

static void
round_signal(void)
{
	for (int i = 0; i < 64; i++)
		NEED(queue->Signal(fence, ++value));
}

static void
round_execute(void)
{
	for (int i = 0; i < 16; i++) {
		ID3D12CommandList *l = lists[i];
		queue->ExecuteCommandLists(1, &l);
	}
}

static void
round_lists(void)
{
	queue->ExecuteCommandLists(LISTS, (ID3D12CommandList **)lists);
}

static void
round_queues(void)
{
	static UINT64 turn;

	for (int i = 0; i < 8; i++) {
		ID3D12CommandList *l = lists[i], *c = compute_list;
		queue->ExecuteCommandLists(1, &l);
		NEED(queue->Signal(other, ++turn));
		NEED(compute->Wait(other, turn));
		compute->ExecuteCommandLists(1, &c);
		NEED(compute->Signal(other, ++turn));
		NEED(queue->Wait(other, turn));
	}
}

static ID3D12Resource *reserved;
static ID3D12Heap *heap;

static int
setup_tiles(void)
{
	D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
	D3D12_HEAP_DESC h = {};
	D3D12_RESOURCE_DESC r = {};

	NEED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
		sizeof(options)));
	if (options.TiledResourcesTier == D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED)
		return 0;
	h.SizeInBytes = TILES * 65536ull;
	h.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
	h.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
	NEED(device->CreateHeap(&h, __uuidof(ID3D12Heap), (void **)&heap));
	r.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	r.Width = TILES * 65536ull;
	r.Height = r.DepthOrArraySize = r.MipLevels = 1;
	r.SampleDesc.Count = 1;
	r.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	NEED(device->CreateReservedResource(&r, D3D12_RESOURCE_STATE_COMMON, NULL,
		__uuidof(ID3D12Resource), (void **)&reserved));
	return 1;
}

static void
round_tiles(void)
{
	static UINT next;

	for (int i = 0; i < 16; i++, next++) {
		D3D12_TILED_RESOURCE_COORDINATE at = {};
		D3D12_TILE_REGION_SIZE size = {};
		D3D12_TILE_RANGE_FLAGS flags = D3D12_TILE_RANGE_FLAG_NONE;
		UINT from = (next * 7) % TILES, count = 1;

		at.X = (next * 2) % TILES;
		size.NumTiles = 1;
		queue->UpdateTileMappings(reserved, 1, &at, &size, heap, 1, &flags,
			&from, &count, D3D12_TILE_MAPPING_FLAG_NONE);
	}
}

static IDXGISwapChain3 *chain;
static ID3D12DescriptorHeap *rtvs;
static ID3D12Resource *buffers[3];
static UINT rtv_size;
static HWND window;

static int
setup_present(void)
{
	const int width = 1920, height = 1080;
	IDXGIFactory4 *factory;
	IDXGISwapChain1 *first;
	WNDCLASSA wc = {};
	DXGI_SWAP_CHAIN_DESC1 s = {};
	D3D12_DESCRIPTOR_HEAP_DESC h = {};

	wc.lpfnWndProc = DefWindowProcA;
	wc.hInstance = GetModuleHandleA(NULL);
	wc.lpszClassName = "d3d12cost";
	RegisterClassA(&wc);
	window = CreateWindowA("d3d12cost", "d3d12cost", WS_POPUP | WS_VISIBLE, 0, 0,
		width, height, NULL, NULL, NULL, NULL);
	NEED(CreateDXGIFactory2(0, __uuidof(IDXGIFactory4), (void **)&factory));
	s.Width = width;
	s.Height = height;
	s.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	s.SampleDesc.Count = 1;
	s.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	s.BufferCount = 3;
	s.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	NEED(factory->CreateSwapChainForHwnd(queue, window, &s, NULL, NULL, &first));
	NEED(first->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&chain));
	h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	h.NumDescriptors = 3;
	NEED(device->CreateDescriptorHeap(&h, __uuidof(ID3D12DescriptorHeap),
		(void **)&rtvs));
	rtv_size = device->GetDescriptorHandleIncrementSize(
		D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	for (UINT i = 0; i < 3; i++) {
		D3D12_CPU_DESCRIPTOR_HANDLE at = rtvs->GetCPUDescriptorHandleForHeapStart();
		at.ptr += i * rtv_size;
		NEED(chain->GetBuffer(i, __uuidof(ID3D12Resource), (void **)&buffers[i]));
		device->CreateRenderTargetView(buffers[i], NULL, at);
	}
	return 1;
}

static void
barrier(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
	D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
	D3D12_RESOURCE_BARRIER b = {};

	b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	b.Transition.pResource = resource;
	b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	b.Transition.StateBefore = from;
	b.Transition.StateAfter = to;
	list->ResourceBarrier(1, &b);
}

static void
round_present(void)
{
	static float shade;
	static ID3D12CommandAllocator *mine;
	static ID3D12GraphicsCommandList *list;
	UINT i = chain->GetCurrentBackBufferIndex();
	D3D12_CPU_DESCRIPTOR_HANDLE at = rtvs->GetCPUDescriptorHandleForHeapStart();
	float colour[4] = { 0, shade, 0.4f, 1 };
	MSG msg;

	while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE))
		DispatchMessageA(&msg);
	if (list == NULL) {
		NEED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
			__uuidof(ID3D12CommandAllocator), (void **)&mine));
		NEED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, mine,
			NULL, __uuidof(ID3D12GraphicsCommandList), (void **)&list));
		NEED(list->Close());
	}
	shade = shade > 0.6f ? 0 : shade + 0.005f;
	at.ptr += i * rtv_size;
	NEED(mine->Reset());
	NEED(list->Reset(mine, NULL));
	barrier(list, buffers[i], D3D12_RESOURCE_STATE_PRESENT,
		D3D12_RESOURCE_STATE_RENDER_TARGET);
	list->ClearRenderTargetView(at, colour, 0, NULL);
	barrier(list, buffers[i], D3D12_RESOURCE_STATE_RENDER_TARGET,
		D3D12_RESOURCE_STATE_PRESENT);
	NEED(list->Close());
	ID3D12CommandList *l = list;
	queue->ExecuteCommandLists(1, &l);
	NEED(chain->Present(0, 0));
}

static const struct {
	const char *name;
	int (*setup)(void);
	void (*round)(void);
} tests[] = {
	{ "signal", NULL, round_signal }, { "execute", NULL, round_execute },
	{ "lists", NULL, round_lists }, { "queues", NULL, round_queues },
	{ "tiles", setup_tiles, round_tiles },
	{ "present", setup_present, round_present },
};

int
main(int argc, char **argv)
{
	double seconds = argc > 1 ? atof(argv[1]) : 3;
	D3D12_COMMAND_QUEUE_DESC q = {};

	setvbuf(stdout, NULL, _IONBF, 0);
	QueryPerformanceFrequency(&frequency);
	NEED(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device),
		(void **)&device));
	q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	NEED(device->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue),
		(void **)&queue));
	q.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
	NEED(device->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue),
		(void **)&compute));
	NEED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
		__uuidof(ID3D12CommandAllocator), (void **)&allocator));
	for (int i = 0; i < LISTS; i++) {
		NEED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
			allocator, NULL, __uuidof(ID3D12GraphicsCommandList),
			(void **)&lists[i]));
		NEED(lists[i]->Close());
	}
	NEED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE,
		__uuidof(ID3D12CommandAllocator), (void **)&compute_allocator));
	NEED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE,
		compute_allocator, NULL, __uuidof(ID3D12GraphicsCommandList),
		(void **)&compute_list));
	NEED(compute_list->Close());
	NEED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence),
		(void **)&fence));
	NEED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence),
		(void **)&other));
	event = CreateEventA(NULL, FALSE, FALSE, NULL);

	for (size_t t = 0; t < sizeof(tests) / sizeof(tests[0]); t++) {
		int wanted = argc < 3;
		for (int a = 2; a < argc; a++)
			wanted |= strcmp(argv[a], tests[t].name) == 0;
		if (!wanted)
			continue;
		if (tests[t].setup != NULL && !tests[t].setup()) {
			printf("%-8s not offered\n", tests[t].name);
			continue;
		}
		wait_card();
		double start = now_us(), end = start + seconds * 1e6, calls = 0, a;
		unsigned rounds = 0;
		do {
			a = now_us();
			tests[t].round();
			calls += now_us() - a;
			wait_card();
			rounds++;
		} while (now_us() < end);
		printf("%-8s %8.1f us a round, %8.1f in the calls (x%u)\n",
			tests[t].name, (now_us() - start) / rounds, calls / rounds, rounds);
	}
	fflush(stdout);
	ExitProcess(0);
}
