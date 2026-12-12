# The neural network of nn.smd in PyTorch, same data and start.
# Run: py -3.10 bench\nn.py cpu   (or cuda)
import time, sys, torch
dev = sys.argv[1]
seed = 12345
def rnd():
    global seed
    seed = (seed * 1103515245 + 12345) % 2147483648
    return seed / 2147483648.0
N, D, H, K = 8192, 16, 128, 10
centers = [rnd() * 4.0 - 2.0 for _ in range(K * D)]
xs, ys = [], []
for n in range(N):
    c = n % K; ys.append(c)
    xs += [centers[c * D + d] + (rnd() - 0.5) * 3.0 for d in range(D)]
w1 = [(rnd() - 0.5) * 0.5 for _ in range(D * H)]
w2 = [(rnd() - 0.5) * 0.5 for _ in range(H * K)]
t = lambda v, *s: torch.tensor(v, dtype=torch.float64, device=dev).reshape(*s)
x, y = t(xs, N, D), torch.tensor(ys, device=dev)
w1, w2 = t(w1, D, H).requires_grad_(), t(w2, H, K).requires_grad_()
b1 = torch.zeros(H, dtype=torch.float64, device=dev, requires_grad=True)
b2 = torch.zeros(K, dtype=torch.float64, device=dev, requires_grad=True)
if dev == "cuda": torch.cuda.synchronize()
t0 = time.perf_counter()
for epoch in range(60):
    z = torch.tanh(x @ w1 + b1) @ w2 + b2
    loss = torch.nn.functional.cross_entropy(z, y)
    if epoch % 10 == 0 or epoch == 59:
        acc = (z.argmax(1) == y).double().mean().item() * 100
        print(f"epoch {epoch}: loss {loss.item():f}, accuracy {acc:f}%")
    for p in (w1, b1, w2, b2): p.grad = None
    loss.backward()
    with torch.no_grad():
        for p in (w1, b1, w2, b2): p -= 0.5 * p.grad
if dev == "cuda": torch.cuda.synchronize()
print(f"{dev} trained in {(time.perf_counter() - t0) * 1000:.0f} ms")
