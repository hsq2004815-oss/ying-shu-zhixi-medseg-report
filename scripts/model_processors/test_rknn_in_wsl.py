import argparse
from pathlib import Path

import numpy as np
from rknn.api import RKNN


def parse_args():
    parser = argparse.ArgumentParser(description="Try running RKNN model with RKNN Toolkit2 in WSL/x86.")
    parser.add_argument("--rknn", required=True)
    parser.add_argument("--input", default="")
    parser.add_argument("--size", type=int, default=240)
    return parser.parse_args()


def make_input(size):
    rng = np.random.default_rng(42)
    return rng.random((1, 1, size, size), dtype=np.float32)


def main():
    args = parse_args()
    rknn_path = Path(args.rknn).resolve()
    if not rknn_path.exists():
        raise FileNotFoundError(rknn_path)

    input_data = make_input(args.size)
    rknn = RKNN(verbose=True)
    try:
        ret = rknn.load_rknn(str(rknn_path))
        print("load_rknn ret =", ret)
        if ret != 0:
            raise RuntimeError(f"load_rknn failed: {ret}")

        ret = rknn.init_runtime()
        print("init_runtime ret =", ret)
        if ret != 0:
            raise RuntimeError(f"init_runtime failed: {ret}")

        outputs = rknn.inference(inputs=[input_data])
        print("outputs =", [(np.asarray(item).shape, np.asarray(item).dtype, float(np.min(item)), float(np.max(item))) for item in outputs])
    finally:
        rknn.release()


if __name__ == "__main__":
    main()
