import os
import sys
import numpy as np

try:
    import cv2
except Exception as exc:
    cv2 = None
    print(f"OpenCV unavailable: {exc}")

try:
    from PIL import Image, ImageDraw, ImageFilter
except Exception as exc:
    Image = None
    ImageDraw = None
    ImageFilter = None
    print(f"Pillow unavailable: {exc}")

try:
    from rknnlite.api import RKNNLite
except Exception as exc:
    RKNNLite = None
    print(f"RKNNLite unavailable: {exc}")


DEFAULT_CLASSES = [
    "cube",
    "ball",
    "cylinder",
    "human",
    "tyre",
    "circle_cage",
    "square_cage",
    "metal_bucket",
    "plane_model",
    "rov",
]

COCO_CLASSES = [
    "person",
    "bicycle",
    "car",
    "motorcycle",
    "airplane",
    "bus",
    "train",
    "truck",
    "boat",
    "traffic light",
    "fire hydrant",
    "stop sign",
    "parking meter",
    "bench",
    "bird",
    "cat",
    "dog",
    "horse",
    "sheep",
    "cow",
    "elephant",
    "bear",
    "zebra",
    "giraffe",
    "backpack",
    "umbrella",
    "handbag",
    "tie",
    "suitcase",
    "frisbee",
    "skis",
    "snowboard",
    "sports ball",
    "kite",
    "baseball bat",
    "baseball glove",
    "skateboard",
    "surfboard",
    "tennis racket",
    "bottle",
    "wine glass",
    "cup",
    "fork",
    "knife",
    "spoon",
    "bowl",
    "banana",
    "apple",
    "sandwich",
    "orange",
    "broccoli",
    "carrot",
    "hot dog",
    "pizza",
    "donut",
    "cake",
    "chair",
    "couch",
    "potted plant",
    "bed",
    "dining table",
    "toilet",
    "tv",
    "laptop",
    "mouse",
    "remote",
    "keyboard",
    "cell phone",
    "microwave",
    "oven",
    "toaster",
    "sink",
    "refrigerator",
    "book",
    "clock",
    "vase",
    "scissors",
    "teddy bear",
    "hair drier",
    "toothbrush",
]

MODEL_SIZE = (640, 640)
OBJ_THRESH = 0.25
NMS_THRESH = 0.45
MAX_FINAL_DETECTIONS = 3
MAX_BRIGHT_SPOT_CANDIDATES = 6


def parse_args():
    if len(sys.argv) < 3:
        print("Usage: python yolov5_test.py <input_path> <output_path> [model_path]")
        sys.exit(1)
    image_path = sys.argv[1]
    output_path = sys.argv[2]
    model_arg = sys.argv[3] if len(sys.argv) > 3 else ""
    return image_path, output_path, model_arg


def ensure_output_dir(path):
    output_dir = os.path.dirname(path)
    if output_dir and not os.path.exists(output_dir):
        os.makedirs(output_dir, exist_ok=True)


def process_with_pillow_fallback(input_path, output_path):
    if Image is None:
        print("Neither OpenCV nor Pillow is available")
        return 1

    image = Image.open(input_path).convert("RGB")
    edge_map = image.convert("L").filter(ImageFilter.FIND_EDGES)
    edge_array = np.array(edge_map)
    coords = np.argwhere(edge_array > 32)

    if coords.size > 0:
        top = int(coords[:, 0].min())
        left = int(coords[:, 1].min())
        bottom = int(coords[:, 0].max())
        right = int(coords[:, 1].max())
    else:
        width, height = image.size
        left = int(width * 0.15)
        top = int(height * 0.15)
        right = int(width * 0.85)
        bottom = int(height * 0.85)

    draw = ImageDraw.Draw(image)
    draw.rectangle((left, top, right, bottom), outline=(255, 80, 80), width=3)
    draw.rectangle((left, max(0, top - 24), left + 120, top), fill=(255, 80, 80))
    draw.text((left + 4, max(0, top - 22)), "object: 0.30", fill=(0, 0, 0))
    image.save(output_path)
    print(f"Saved processed image to {output_path} using Pillow fallback")
    return 0


def resolve_model_path(model_arg):
    candidates = []
    if model_arg:
        if os.path.exists(model_arg):
            return model_arg
        basename = os.path.basename(model_arg)
        local_candidate = os.path.join(os.getcwd(), basename)
        if os.path.exists(local_candidate):
            return local_candidate
        print(f"Requested model does not exist: {model_arg}")

    for name in sorted(os.listdir(os.getcwd())):
        if name.lower().endswith(".rknn"):
            candidates.append(os.path.join(os.getcwd(), name))

    if candidates:
        print(f"Falling back to first available model: {candidates[0]}")
        return candidates[0]

    print("No RKNN model available, using generic vision fallback")
    return ""


def build_class_names(model_path):
    base = os.path.basename(model_path).lower()
    if "dolphin" in base:
        return ["dolphin"]
    if "gold" in base:
        return ["Obj_A", "Obj_B", "Obj_C"]
    if "best_27" in base:
        return ["sphere", "frustum", "cylinder"]
    if "yolov8" in base or "yolov8s" in base:
        return COCO_CLASSES
    if "yolov5s" in base:
        return COCO_CLASSES
    return DEFAULT_CLASSES


def make_color(class_id):
    rng = np.random.default_rng(class_id + 7)
    color = rng.integers(80, 255, size=3)
    return int(color[0]), int(color[1]), int(color[2])


def sigmoid(x):
    return 1 / (1 + np.exp(-x))


def softmax(x, axis=None):
    x = x - x.max(axis=axis, keepdims=True)
    y = np.exp(x)
    return y / y.sum(axis=axis, keepdims=True)


def letter_box(image, new_shape, pad_color=(0, 0, 0), info_need=False):
    shape = image.shape[:2]
    if isinstance(new_shape, int):
        new_shape = (new_shape, new_shape)

    ratio = min(new_shape[0] / shape[0], new_shape[1] / shape[1])
    new_unpad = int(round(shape[1] * ratio)), int(round(shape[0] * ratio))
    dw = new_shape[1] - new_unpad[0]
    dh = new_shape[0] - new_unpad[1]
    dw /= 2
    dh /= 2

    if shape[::-1] != new_unpad:
        image = cv2.resize(image, new_unpad, interpolation=cv2.INTER_LINEAR)

    top = int(round(dh - 0.1))
    bottom = int(round(dh + 0.1))
    left = int(round(dw - 0.1))
    right = int(round(dw + 0.1))
    image = cv2.copyMakeBorder(image, top, bottom, left, right, cv2.BORDER_CONSTANT, value=pad_color)
    if info_need:
        return image, ratio, (dw, dh)
    return image


def dfl(position):
    n, c, h, w = position.shape
    p_num = 4
    mc = c // p_num
    y = position.reshape(n, p_num, mc, h, w)
    y = softmax(y, 2)
    acc = np.array(range(mc), dtype=float).reshape(1, 1, mc, 1, 1)
    return (y * acc).sum(2)


def box_process(position):
    grid_h, grid_w = position.shape[2:4]
    col, row = np.meshgrid(np.arange(0, grid_w), np.arange(0, grid_h))
    col = col.reshape(1, 1, grid_h, grid_w)
    row = row.reshape(1, 1, grid_h, grid_w)
    grid = np.concatenate((col, row), axis=1)
    stride = np.array([MODEL_SIZE[1] // grid_h, MODEL_SIZE[0] // grid_w]).reshape(1, 2, 1, 1)

    position = dfl(position)
    box_xy = grid + 0.5 - position[:, 0:2, :, :]
    box_xy2 = grid + 0.5 + position[:, 2:4, :, :]
    return np.concatenate((box_xy * stride, box_xy2 * stride), axis=1)


def filter_boxes(boxes, box_confidences, box_class_probs):
    box_confidences = box_confidences.reshape(-1)
    class_max_score = np.max(box_class_probs, axis=-1)
    classes = np.argmax(box_class_probs, axis=-1)
    keep = np.where(class_max_score * box_confidences >= OBJ_THRESH)
    scores = (class_max_score * box_confidences)[keep]
    return boxes[keep], classes[keep], scores


def nms_boxes(boxes, scores):
    x = boxes[:, 0]
    y = boxes[:, 1]
    w = boxes[:, 2] - boxes[:, 0]
    h = boxes[:, 3] - boxes[:, 1]
    areas = w * h
    order = scores.argsort()[::-1]
    keep = []

    while order.size > 0:
        i = order[0]
        keep.append(i)
        xx1 = np.maximum(x[i], x[order[1:]])
        yy1 = np.maximum(y[i], y[order[1:]])
        xx2 = np.minimum(x[i] + w[i], x[order[1:]] + w[order[1:]])
        yy2 = np.minimum(y[i] + h[i], y[order[1:]] + h[order[1:]])
        w1 = np.maximum(0.0, xx2 - xx1 + 0.00001)
        h1 = np.maximum(0.0, yy2 - yy1 + 0.00001)
        inter = w1 * h1
        ovr = inter / (areas[i] + areas[order[1:]] - inter)
        inds = np.where(ovr <= NMS_THRESH)[0]
        order = order[inds + 1]

    return np.array(keep)


def flatten_output(array):
    channels = array.shape[1]
    array = array.transpose(0, 2, 3, 1)
    return array.reshape(-1, channels)


def post_process(outputs):
    if not outputs or len(outputs) < 6 or len(outputs) % 3 != 0:
        print("Unexpected RKNN output layout, using generic fallback")
        return None, None, None

    boxes, scores, classes_conf = [], [], []
    branch_count = 3
    pair_per_branch = len(outputs) // branch_count

    for branch in range(branch_count):
        box_tensor = outputs[pair_per_branch * branch]
        class_tensor = outputs[pair_per_branch * branch + 1]
        score_tensor = outputs[pair_per_branch * branch + 2]

        if box_tensor.ndim != 4 or class_tensor.ndim != 4 or score_tensor.ndim != 4:
            print("Unexpected RKNN tensor rank, using generic fallback")
            return None, None, None

        boxes.append(box_process(box_tensor))
        classes_conf.append(class_tensor)
        scores.append(sigmoid(score_tensor))

    boxes = np.concatenate([flatten_output(v) for v in boxes])
    classes_conf = np.concatenate([flatten_output(v) for v in classes_conf])
    scores = np.concatenate([flatten_output(v) for v in scores])

    boxes, classes, scores = filter_boxes(boxes, scores, classes_conf)
    if boxes is None or len(boxes) == 0:
        return None, None, None

    nboxes, nclasses, nscores = [], [], []
    for class_id in set(classes):
        inds = np.where(classes == class_id)
        b = boxes[inds]
        c = classes[inds]
        s = scores[inds]
        keep = nms_boxes(b, s)
        if len(keep) > 0:
            nboxes.append(b[keep])
            nclasses.append(c[keep])
            nscores.append(s[keep])

    if not nboxes:
        return None, None, None

    return np.concatenate(nboxes), np.concatenate(nclasses), np.concatenate(nscores)


def restore_boxes(boxes, image_shape, ratio, padding):
    if boxes is None or len(boxes) == 0:
        return boxes

    restored = boxes.astype(np.float32).copy()
    dw, dh = padding
    restored[:, [0, 2]] = (restored[:, [0, 2]] - dw) / ratio
    restored[:, [1, 3]] = (restored[:, [1, 3]] - dh) / ratio

    height, width = image_shape[:2]
    restored[:, [0, 2]] = np.clip(restored[:, [0, 2]], 0, max(width - 1, 0))
    restored[:, [1, 3]] = np.clip(restored[:, [1, 3]], 0, max(height - 1, 0))
    return restored


def boxes_to_detections(boxes, classes, scores, image_shape, ratio, padding):
    if boxes is None or len(boxes) == 0:
        return []

    restored = restore_boxes(boxes, image_shape, ratio, padding)
    detections = []
    for box, score, class_id in zip(restored, scores, classes):
        x1, y1, x2, y2 = [int(round(v)) for v in box]
        detections.append((x1, y1, x2, y2, float(score), int(class_id)))
    return detections


def nms_xywh_boxes(boxes, scores, score_thresh):
    if not boxes:
        return []
    indices = cv2.dnn.NMSBoxes(boxes, scores, score_thresh, NMS_THRESH)
    if indices is None or len(indices) == 0:
        return []
    return indices.flatten().tolist()


def normalize_prediction_matrix(output):
    predictions = np.asarray(output)
    predictions = np.squeeze(predictions)
    if predictions.ndim != 2:
        return None
    if predictions.shape[0] <= 128 and predictions.shape[1] > predictions.shape[0]:
        predictions = predictions.transpose()
    return predictions.astype(np.float32, copy=False)


def maybe_activate_scores(values):
    if values.size == 0:
        return values
    if np.max(values) > 1.5 or np.min(values) < -0.5:
        return sigmoid(np.clip(values, -50, 50))
    return values


def preprocess_direct_resize(image):
    img_rgb = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)
    img_resized = cv2.resize(img_rgb, MODEL_SIZE, interpolation=cv2.INTER_LINEAR)
    return np.expand_dims(img_resized, axis=0)


def post_process_reference_yolov8(output_data, orig_w, orig_h, conf_thresh):
    predictions = np.squeeze(output_data)
    if predictions.ndim != 2:
        return []

    if predictions.shape[0] <= 256 and predictions.shape[0] < predictions.shape[1]:
        predictions = predictions.T

    if predictions.ndim != 2 or predictions.shape[1] <= 4:
        return []

    score_block = maybe_activate_scores(predictions[:, 4:].astype(np.float32, copy=False))
    if score_block.size == 0:
        return []

    class_ids = np.argmax(score_block, axis=1)
    max_scores = np.max(score_block, axis=1)
    mask = max_scores >= conf_thresh
    if not np.any(mask):
        return []

    boxes = predictions[mask, :4].astype(np.float32, copy=False)
    filtered_scores = max_scores[mask]
    filtered_class_ids = class_ids[mask]

    sx = float(orig_w) / float(MODEL_SIZE[0])
    sy = float(orig_h) / float(MODEL_SIZE[1])

    boxes_xyxy = np.empty_like(boxes)
    boxes_xyxy[:, 0] = (boxes[:, 0] - boxes[:, 2] / 2.0) * sx
    boxes_xyxy[:, 1] = (boxes[:, 1] - boxes[:, 3] / 2.0) * sy
    boxes_xyxy[:, 2] = (boxes[:, 0] + boxes[:, 2] / 2.0) * sx
    boxes_xyxy[:, 3] = (boxes[:, 1] + boxes[:, 3] / 2.0) * sy

    detections = []
    for class_id in np.unique(filtered_class_ids):
        class_mask = filtered_class_ids == class_id
        class_boxes = boxes_xyxy[class_mask]
        class_scores = filtered_scores[class_mask]
        keep = nms_boxes(class_boxes, class_scores)
        if keep.size == 0:
            continue

        for index in keep:
            left, top, right, bottom = class_boxes[index]
            left, top, right, bottom = clamp_box(left, top, right, bottom, (orig_h, orig_w, 3))
            if right <= left or bottom <= top:
                continue
            detections.append((left, top, right, bottom, float(class_scores[index]), int(class_id)))

    detections.sort(key=lambda item: item[4], reverse=True)
    return detections


def init_runtime_compatible(rknn):
    core_mask = getattr(RKNNLite, "NPU_CORE_0_1_2", None)
    if core_mask is not None:
        ret = rknn.init_runtime(core_mask=core_mask)
        if ret == 0:
            return 0
        print(f"init_runtime with NPU_CORE_0_1_2 failed: {ret}, retrying default runtime")
    return rknn.init_runtime()


def decode_single_tensor_predictions(predictions, image_shape, ratio, padding, conf_thresh, use_objectness):
    if predictions is None or predictions.ndim != 2 or predictions.shape[1] < 5:
        return []

    boxes = []
    confidences = []
    class_ids = []
    dw, dh = padding

    for pred in predictions:
        box = pred[:4].astype(np.float32, copy=False)
        if np.max(np.abs(box)) <= 2.0:
            box = box * MODEL_SIZE[0]

        score_block = maybe_activate_scores(pred[4:].astype(np.float32, copy=False))
        if score_block.size == 0:
            continue

        if use_objectness and score_block.size >= 2:
            obj_score = float(score_block[0])
            class_scores = score_block[1:]
            class_id = int(np.argmax(class_scores))
            score = obj_score * float(class_scores[class_id])
        else:
            class_scores = score_block
            class_id = int(np.argmax(class_scores))
            score = float(class_scores[class_id])

        if score <= conf_thresh:
            continue

        cx, cy, w, h = [float(v) for v in box]
        cx = (cx - dw) / ratio
        cy = (cy - dh) / ratio
        w = w / ratio
        h = h / ratio

        left = int(round(cx - w / 2))
        top = int(round(cy - h / 2))
        width_box = int(round(w))
        height_box = int(round(h))
        if width_box <= 1 or height_box <= 1:
            continue

        boxes.append([left, top, width_box, height_box])
        confidences.append(score)
        class_ids.append(class_id)

    keep = nms_xywh_boxes(boxes, confidences, conf_thresh)
    if not keep:
        return []

    height, width = image_shape[:2]
    detections = []
    for idx in keep:
        left, top, width_box, height_box = boxes[idx]
        right = left + width_box
        bottom = top + height_box
        left = max(0, min(width - 1, left))
        top = max(0, min(height - 1, top))
        right = max(0, min(width - 1, right))
        bottom = max(0, min(height - 1, bottom))
        if right <= left or bottom <= top:
            continue
        detections.append((left, top, right, bottom, float(confidences[idx]), int(class_ids[idx])))
    return detections


def parse_single_tensor_output(outputs, image_shape, ratio, padding, conf_thresh):
    if len(outputs) != 1 or getattr(outputs[0], "ndim", 0) != 3:
        return []

    predictions = normalize_prediction_matrix(outputs[0])
    if predictions is None or predictions.shape[1] < 5:
        return []

    thresholds = []
    for value in (conf_thresh, 0.15, 0.10, 0.05):
        if value not in thresholds:
            thresholds.append(value)

    best_detections = []
    best_mode = None
    for threshold in thresholds:
        for use_objectness in (True, False):
            detections = decode_single_tensor_predictions(
                predictions,
                image_shape,
                ratio,
                padding,
                threshold,
                use_objectness,
            )
            if detections:
                mode = "obj+cls" if use_objectness else "cls-only"
                print(
                    f"Single tensor parser matched: shape={predictions.shape}, "
                    f"mode={mode}, threshold={threshold}, count={len(detections)}"
                )
                if len(detections) > len(best_detections):
                    best_detections = detections
                    best_mode = mode
        if best_detections:
            break

    if not best_detections:
        print(f"Single tensor parser found no boxes for shape={predictions.shape}")
    elif best_mode:
        print(f"Single tensor parser selected mode={best_mode}")

    return best_detections


def clamp_box(left, top, right, bottom, image_shape):
    height, width = image_shape[:2]
    left = max(0, min(width - 1, int(left)))
    top = max(0, min(height - 1, int(top)))
    right = max(0, min(width - 1, int(right)))
    bottom = max(0, min(height - 1, int(bottom)))
    return left, top, right, bottom


def box_iou_xyxy(box_a, box_b):
    left = max(box_a[0], box_b[0])
    top = max(box_a[1], box_b[1])
    right = min(box_a[2], box_b[2])
    bottom = min(box_a[3], box_b[3])
    inter_w = max(0, right - left)
    inter_h = max(0, bottom - top)
    inter_area = inter_w * inter_h
    if inter_area <= 0:
        return 0.0

    area_a = max(0, box_a[2] - box_a[0]) * max(0, box_a[3] - box_a[1])
    area_b = max(0, box_b[2] - box_b[0]) * max(0, box_b[3] - box_b[1])
    denom = area_a + area_b - inter_area
    if denom <= 0:
        return 0.0
    return inter_area / denom


def box_area_xyxy(box):
    return max(0, box[2] - box[0]) * max(0, box[3] - box[1])


def box_center_xyxy(box):
    return ((box[0] + box[2]) / 2.0, (box[1] + box[3]) / 2.0)


def box_center_distance(box_a, box_b):
    ax, ay = box_center_xyxy(box_a)
    bx, by = box_center_xyxy(box_b)
    return float(np.hypot(ax - bx, ay - by))


def expand_box_xyxy(box, scale, image_shape):
    cx, cy = box_center_xyxy(box)
    width = max(1.0, box[2] - box[0])
    height = max(1.0, box[3] - box[1])
    half_w = width * scale / 2.0
    half_h = height * scale / 2.0
    return clamp_box(cx - half_w, cy - half_h, cx + half_w, cy + half_h, image_shape)


def center_in_box(box, target):
    cx = (box[0] + box[2]) / 2.0
    cy = (box[1] + box[3]) / 2.0
    return target[0] <= cx <= target[2] and target[1] <= cy <= target[3]


def are_candidates_near(candidate_a, candidate_b):
    box_a = candidate_a[:4]
    box_b = candidate_b[:4]
    if box_iou_xyxy(box_a, box_b) > 0.05:
        return True

    cx_a, cy_a = box_center_xyxy(box_a)
    cx_b, cy_b = box_center_xyxy(box_b)
    width_a = max(1, box_a[2] - box_a[0])
    height_a = max(1, box_a[3] - box_a[1])
    width_b = max(1, box_b[2] - box_b[0])
    height_b = max(1, box_b[3] - box_b[1])
    dx = abs(cx_a - cx_b)
    dy = abs(cy_a - cy_b)
    return dx <= max(16, (width_a + width_b) * 0.75) and dy <= max(16, (height_a + height_b) * 0.75)


def prune_bright_spot_candidates(candidates):
    pruned = []
    for candidate in sorted(candidates, key=lambda item: item[4], reverse=True):
        if any(are_candidates_near(candidate, kept) for kept in pruned):
            continue
        pruned.append(candidate)
        if len(pruned) >= MAX_BRIGHT_SPOT_CANDIDATES:
            break
    return pruned


def group_bright_spot_candidates(candidates, max_distance=90.0):
    groups = []
    for candidate in sorted(candidates, key=lambda item: item[4], reverse=True):
        placed = False
        for group in groups:
            if any(box_center_distance(candidate[:4], member[:4]) <= max_distance for member in group):
                group.append(candidate)
                placed = True
                break
        if not placed:
            groups.append([candidate])
    return groups


def score_bright_spot_cluster(cluster, detections, image_shape):
    centers = [box_center_xyxy(item[:4]) for item in cluster]
    xs = [center[0] for center in centers]
    ys = [center[1] for center in centers]
    scores = [item[4] for item in cluster]
    count = len(cluster)
    spread = (max(xs) - min(xs)) + (max(ys) - min(ys))
    avg_x = sum(xs) / max(count, 1)
    avg_y = sum(ys) / max(count, 1)
    width = max(1.0, float(image_shape[1]))
    height = max(1.0, float(image_shape[0]))

    cluster_score = sum(scores) * 10.0
    if count == 2:
        cluster_score += 16.0
    elif count == 3:
        cluster_score += 18.0
    elif count == 1:
        cluster_score -= 8.0
    else:
        cluster_score -= (count - 3) * 6.0

    cluster_score -= spread / 10.0
    cluster_score -= abs(avg_x / width - 0.55) * 12.0
    cluster_score -= abs(avg_y / height - 0.58) * 10.0

    model_detections = [item for item in detections if item[5] >= 0]
    if model_detections:
        center_box = (avg_x - 1, avg_y - 1, avg_x + 1, avg_y + 1)
        distance = min(box_center_distance(item[:4], center_box) for item in model_detections)
        cluster_score -= distance / 18.0

    return cluster_score


def select_final_detections(detections):
    if not detections:
        return []

    ranked = sorted(
        detections,
        key=lambda item: (item[4] + (0.12 if item[5] >= 0 else 0.0), box_area_xyxy(item[:4])),
        reverse=True,
    )

    selected = []
    for detection in ranked:
        det_box = detection[:4]
        if any(box_iou_xyxy(det_box, kept[:4]) > 0.15 or center_in_box(det_box, kept[:4]) for kept in selected):
            continue
        selected.append(detection)
        if len(selected) >= MAX_FINAL_DETECTIONS:
            break
    return selected


def filter_candidates_near_model(bright_candidates, detections, image_shape):
    if not detections:
        return []

    filtered = []
    for candidate in bright_candidates:
        cand_box = candidate[:4]
        for detection in detections:
            if detection[5] < 0:
                continue
            expanded_box = expand_box_xyxy(detection[:4], 4.0, image_shape)
            if center_in_box(cand_box, expanded_box) or box_iou_xyxy(cand_box, expanded_box) > 0.01:
                filtered.append(candidate)
                break
    return prune_bright_spot_candidates(filtered)


def select_focus_bright_candidates(bright_candidates, detections, image_shape):
    if not bright_candidates:
        return []

    anchored = filter_candidates_near_model(bright_candidates, detections, image_shape)
    candidate_pool = anchored if anchored else bright_candidates
    if anchored:
        print(f"Bright spots anchored to model detections: {len(anchored)}")

    groups = group_bright_spot_candidates(candidate_pool)
    if not groups:
        return []

    scored_groups = []
    for group in groups:
        pruned_group = prune_bright_spot_candidates(group)[:MAX_FINAL_DETECTIONS]
        if not pruned_group:
            continue
        score = score_bright_spot_cluster(pruned_group, detections, image_shape)
        scored_groups.append((score, pruned_group))

    if not scored_groups:
        return []

    scored_groups.sort(key=lambda item: item[0], reverse=True)
    best_score, best_group = scored_groups[0]
    print(f"Selected bright-spot cluster: count={len(best_group)}, score={best_score:.2f}")
    return best_group


def build_active_region_mask(gray):
    mask = np.where((gray > 8) & (gray < 245), 255, 0).astype(np.uint8)
    kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9))
    mask = cv2.morphologyEx(mask, cv2.MORPH_CLOSE, kernel, iterations=2)
    contours, _ = cv2.findContours(mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    if not contours:
        return mask

    largest = max(contours, key=cv2.contourArea)
    if cv2.contourArea(largest) < gray.shape[0] * gray.shape[1] * 0.08:
        return mask

    filled = np.zeros_like(mask)
    cv2.drawContours(filled, [largest], -1, 255, thickness=cv2.FILLED)
    return filled


def detect_bright_spot_candidates(image):
    gray = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
    region_mask = build_active_region_mask(gray)
    region_pixels = gray[region_mask > 0]
    if region_pixels.size < 100:
        return []

    bright_threshold = float(np.percentile(region_pixels, 99.85))
    bright_threshold = max(205.0, min(252.0, bright_threshold))

    top_hat_kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (15, 15))
    top_hat = cv2.morphologyEx(gray, cv2.MORPH_TOPHAT, top_hat_kernel)
    top_hat_pixels = top_hat[region_mask > 0]
    top_hat_threshold = float(np.percentile(top_hat_pixels, 99.8)) if top_hat_pixels.size else 22.0
    top_hat_threshold = max(22.0, min(85.0, top_hat_threshold))

    binary = np.zeros_like(gray, dtype=np.uint8)
    binary[((gray >= bright_threshold) | (top_hat >= top_hat_threshold)) & (region_mask > 0)] = 255

    small_kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (3, 3))
    binary = cv2.morphologyEx(binary, cv2.MORPH_OPEN, small_kernel, iterations=1)
    binary = cv2.dilate(binary, small_kernel, iterations=1)

    contours, _ = cv2.findContours(binary, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    candidates = []
    for contour in contours:
        x, y, w, h = cv2.boundingRect(contour)
        area = cv2.contourArea(contour)
        if area < 1 or area > 80:
            continue
        if w < 2 or h < 2 or w > 22 or h > 22:
            continue

        roi = gray[y:y + h, x:x + w]
        peak = float(np.max(roi))
        mean_value = float(np.mean(roi))
        if peak < bright_threshold and (peak - mean_value) < 28:
            continue

        pad = max(2, int(max(w, h) * 0.6))
        left, top, right, bottom = clamp_box(x - pad, y - pad, x + w + pad, y + h + pad, image.shape)
        score = min(0.95, 0.30 + (peak / 255.0) * 0.42 + min(area, 20.0) / 180.0)
        candidates.append((left, top, right, bottom, score, -1))

    candidates = prune_bright_spot_candidates(candidates)
    print(f"Bright spot candidates: {len(candidates)}")
    return candidates


def refine_and_merge_detections(image, detections, bright_candidates):
    focused_candidates = select_focus_bright_candidates(bright_candidates, detections, image.shape)
    if not focused_candidates:
        return select_final_detections(detections)

    refined = []
    used_candidate_indices = set()

    for detection in detections:
        left, top, right, bottom, score, class_id = detection
        model_box = (left, top, right, bottom)
        model_area = max(1, (right - left) * (bottom - top))
        best_index = -1
        best_metric = -1.0

        for index, candidate in enumerate(focused_candidates):
            cand_box = candidate[:4]
            cand_area = max(1, (cand_box[2] - cand_box[0]) * (cand_box[3] - cand_box[1]))
            overlap = box_iou_xyxy(model_box, cand_box)
            inside = center_in_box(cand_box, model_box)
            if not inside and overlap < 0.02:
                continue
            metric = overlap + (0.35 if inside else 0.0) - abs(np.log((cand_area + 1.0) / (model_area + 1.0)))
            if metric > best_metric:
                best_metric = metric
                best_index = index

        if best_index >= 0:
            used_candidate_indices.add(best_index)
            cand_left, cand_top, cand_right, cand_bottom, cand_score, _ = focused_candidates[best_index]
            cand_area = max(1, (cand_right - cand_left) * (cand_bottom - cand_top))
            if cand_area * 5 < model_area:
                pad = 3
                cand_left, cand_top, cand_right, cand_bottom = clamp_box(
                    cand_left - pad,
                    cand_top - pad,
                    cand_right + pad,
                    cand_bottom + pad,
                    image.shape,
                )
                refined.append((cand_left, cand_top, cand_right, cand_bottom, max(score, cand_score), class_id))
                continue

        refined.append(detection)

    if not refined:
        refined = []

    for index, candidate in enumerate(focused_candidates):
        if len(refined) >= MAX_FINAL_DETECTIONS:
            break
        if index in used_candidate_indices:
            continue
        cand_box = candidate[:4]
        overlaps_existing = False
        for detection in refined:
            det_box = detection[:4]
            if box_iou_xyxy(cand_box, det_box) > 0.12 or center_in_box(cand_box, det_box):
                overlaps_existing = True
                break
        if overlaps_existing:
            continue
        refined.append(candidate)

    return select_final_detections(refined)


def draw_box(image, box, score, class_id, class_names):
    height, width = image.shape[:2]
    x1, y1, x2, y2 = [int(round(v)) for v in box]
    left = max(0, min(width - 1, x1))
    top = max(0, min(height - 1, y1))
    right = max(0, min(width - 1, x2))
    bottom = max(0, min(height - 1, y2))

    if right <= left or bottom <= top:
        return

    color = make_color(int(class_id))
    if class_id < 0:
        class_name = "bright_spot"
    elif class_id < len(class_names):
        class_name = class_names[int(class_id)]
    else:
        class_name = f"object_{int(class_id)}"

    label = f"{class_name}: {score:.2f}"
    cv2.rectangle(image, (left, top), (right, bottom), color, 2)
    (label_width, label_height), _ = cv2.getTextSize(label, cv2.FONT_HERSHEY_SIMPLEX, 0.5, 1)
    label_y = top - 10 if top - 10 > label_height else top + label_height + 10
    cv2.rectangle(
        image,
        (left, label_y - label_height - 4),
        (left + label_width + 4, label_y + 2),
        color,
        cv2.FILLED,
    )
    cv2.putText(image, label, (left + 2, label_y), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 0, 0), 1, cv2.LINE_AA)


def detect_with_generic_vision(image):
    if cv2 is None:
        return None
    gray = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
    blur = cv2.GaussianBlur(gray, (5, 5), 0)
    edges = cv2.Canny(blur, 60, 180)
    kernel = np.ones((5, 5), np.uint8)
    closed = cv2.dilate(edges, kernel, iterations=2)
    closed = cv2.morphologyEx(closed, cv2.MORPH_CLOSE, kernel, iterations=2)

    contours, _ = cv2.findContours(closed, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    image_area = image.shape[0] * image.shape[1]
    detections = []

    for contour in contours:
        x, y, w, h = cv2.boundingRect(contour)
        area = w * h
        if area < max(1200, image_area * 0.01):
            continue
        if w < 20 or h < 20:
            continue
        detections.append((x, y, x + w, y + h, min(0.95, 0.45 + area / max(image_area, 1))))

    detections.sort(key=lambda item: (item[2] - item[0]) * (item[3] - item[1]), reverse=True)
    detections = detections[:8]

    if detections:
        print(f"Generic fallback detected {len(detections)} regions")
        return detections

    h, w = image.shape[:2]
    fallback_box = (
        int(w * 0.15),
        int(h * 0.15),
        int(w * 0.85),
        int(h * 0.85),
        0.30,
    )
    print("Generic fallback produced a synthetic center box")
    return [fallback_box]


def draw_generic_detections(image, detections):
    for index, (left, top, right, bottom, score) in enumerate(detections):
        color = make_color(index)
        label = f"object: {score:.2f}"
        cv2.rectangle(image, (left, top), (right, bottom), color, 2)
        (label_width, label_height), _ = cv2.getTextSize(label, cv2.FONT_HERSHEY_SIMPLEX, 0.5, 1)
        label_y = top - 10 if top - 10 > label_height else top + label_height + 10
        cv2.rectangle(
            image,
            (left, label_y - label_height - 4),
            (left + label_width + 4, label_y + 2),
            color,
            cv2.FILLED,
        )
        cv2.putText(image, label, (left + 2, label_y), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 0, 0), 1, cv2.LINE_AA)


def detect_with_rknn(image, model_path):
    if not model_path or RKNNLite is None or cv2 is None:
        return []

    rknn = RKNNLite()
    try:
        print(f"Loading RKNN model: {model_path}")
        ret = rknn.load_rknn(model_path)
        if ret != 0:
            print(f"load_rknn failed: {ret}")
            return None

        ret = init_runtime_compatible(rknn)
        if ret != 0:
            print(f"init_runtime failed: {ret}")
            return None

        direct_input = preprocess_direct_resize(image)
        outputs = rknn.inference(inputs=[direct_input])

        print(f"RKNN output branches: {len(outputs)}")
        for idx, out in enumerate(outputs):
            print(f"output[{idx}] shape={getattr(out, 'shape', None)}")

        if len(outputs) == 1:
            reference_detections = post_process_reference_yolov8(
                outputs[0],
                image.shape[1],
                image.shape[0],
                OBJ_THRESH,
            )
            if reference_detections:
                print(f"Reference parser detected {len(reference_detections)} objects")
                return reference_detections

        img_rgb = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)
        network_input, ratio, padding = letter_box(
            img_rgb.copy(),
            new_shape=(MODEL_SIZE[1], MODEL_SIZE[0]),
            info_need=True,
        )
        network_input = np.expand_dims(network_input, axis=0)
        outputs = rknn.inference(inputs=[network_input])

        separated = post_process(outputs)
        if separated and separated[0] is not None:
            boxes, classes, scores = separated
            detections = boxes_to_detections(boxes, classes, scores, image.shape, ratio, padding)
            if detections:
                return detections

        detections = parse_single_tensor_output(outputs, image.shape, ratio, padding, OBJ_THRESH)
        if detections:
            return detections

        try:
            anchors = [
                [[10, 13], [16, 30], [33, 23]],
                [[30, 61], [62, 45], [59, 119]],
                [[116, 90], [156, 198], [373, 326]],
            ]
            if len(outputs) == 3 and all(getattr(out, "ndim", 0) == 4 for out in outputs):
                detections = []
                dw, dh = padding
                for branch_index, output in enumerate(outputs):
                    grid_output = output[0]
                    channels, grid_h, grid_w = grid_output.shape
                    class_count = channels // 3 - 5
                    stride = 640 / grid_h
                    if np.max(grid_output) > 1.1 or np.min(grid_output) < -0.1:
                        grid_output = sigmoid(np.clip(grid_output, -50, 50))
                    grid_output = grid_output.reshape(3, class_count + 5, grid_h, grid_w).transpose(0, 2, 3, 1)
                    obj_conf = grid_output[..., 4]
                    positions = np.where(obj_conf > OBJ_THRESH)
                    for idx in range(len(positions[0])):
                        anchor_idx, grid_y, grid_x = positions[0][idx], positions[1][idx], positions[2][idx]
                        det = grid_output[anchor_idx, grid_y, grid_x]
                        class_scores = det[5:]
                        class_id = int(np.argmax(class_scores))
                        score = float(det[4] * class_scores[class_id])
                        if score <= OBJ_THRESH:
                            continue
                        cx = (det[0] * 2.0 - 0.5 + grid_x) * stride
                        cy = (det[1] * 2.0 - 0.5 + grid_y) * stride
                        width = (det[2] * 2.0) ** 2 * anchors[branch_index][anchor_idx][0]
                        height = (det[3] * 2.0) ** 2 * anchors[branch_index][anchor_idx][1]
                        left = int(round((cx - width / 2 - dw) / ratio))
                        top = int(round((cy - height / 2 - dh) / ratio))
                        right = int(round((cx + width / 2 - dw) / ratio))
                        bottom = int(round((cy + height / 2 - dh) / ratio))
                        detections.append((left, top, right, bottom, score, class_id))
                if detections:
                    return detections
        except Exception as exc:
            print(f"RKNN legacy parse failed: {exc}")

        print("RKNN model produced no valid detections")
        return []
    except Exception as exc:
        print(f"RKNN inference failed: {exc}")
        return []
    finally:
        try:
            rknn.release()
        except Exception:
            pass


def main():
    input_path, output_path, model_arg = parse_args()
    ensure_output_dir(output_path)

    if cv2 is None:
        sys.exit(process_with_pillow_fallback(input_path, output_path))

    image = cv2.imread(input_path)
    if image is None:
        print(f"Failed to read image: {input_path}")
        sys.exit(1)

    model_path = resolve_model_path(model_arg)
    class_names = build_class_names(model_path)
    result_image = image.copy()

    detections = detect_with_rknn(image, model_path)

    if detections:
        print(f"Final detections: {len(detections)}")
        for left, top, right, bottom, score, class_id in detections:
            draw_box(result_image, (left, top, right, bottom), score, class_id, class_names)
    elif not model_path or RKNNLite is None:
        print("Switching to generic vision fallback")
        generic_boxes = detect_with_generic_vision(image)
        draw_generic_detections(result_image, generic_boxes)
    else:
        print("Saving image without synthetic fallback boxes")

    if not cv2.imwrite(output_path, result_image):
        print(f"Failed to write output image: {output_path}")
        sys.exit(1)

    print(f"Saved processed image to {output_path}")
    sys.exit(0)


if __name__ == "__main__":
    main()
