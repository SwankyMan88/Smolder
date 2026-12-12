# The GPU matrix multiply in PyTorch, to compare with gpu_matmul.smd.
# Run: py -3.10 bench\gpu_matmul.py
import time, torch
for dt in (torch.float64, torch.float32):
    for n in (512, 1024, 2048):
        i = torch.arange(n * n)
        a = ((i % 7) * 0.5).to(dt).reshape(n, n); b = ((i % 5) * 0.25).to(dt).reshape(n, n)
        for rep in range(2):
            torch.cuda.synchronize(); t = time.perf_counter()
            c = (a.cuda() @ b.cuda()).cpu()
            ms = (time.perf_counter() - t) * 1000
        print(dt, n, f"{ms:.1f} ms", c.double().sum().item())
