# -*- coding: utf-8 -*-
"""
2D Unet-like architecture code in Pytorch
"""
import math
import numpy as np
from model.layers import *
from model.dsbn import DomainSpecificBatchNorm2d
import torch.nn as nn
import torch.nn.functional as F
import torch
from .enltb import ENLTB
from .vmamba import VSSBlock, partial

class MyUpsample2(nn.Module):
    def forward(self, x):
        return x[:, :, :, None, :, None].expand(-1, -1, -1, 2, -1, 2).reshape(x.size(0), x.size(1), x.size(2)*2, x.size(3)*2)


def normalization(planes, norm='gn', num_domains=None, momentum=0.1):
    if norm == 'dsbn':
        m = DomainSpecificBatchNorm2d(planes, num_domains=num_domains, momentum=momentum)
    elif norm == 'bn':
        m = nn.BatchNorm2d(planes)
    elif norm == 'gn':
        m = nn.GroupNorm(1, planes)
    elif norm == 'in':
        m = nn.InstanceNorm2d(planes)
    else:
        raise ValueError('Normalization type {} is not supporter'.format(norm))
    return m


class ConvD(nn.Module):
    def __init__(self, inplanes, planes, norm='bn', first=False, num_domains=None, momentum=0.1, use_vss=True):
        super(ConvD, self).__init__()
        self.first = first
        self.use_vss = use_vss

        # 原有的卷积层
        self.conv1 = nn.Conv2d(inplanes, planes, 3, 1, 1, bias=True)
        self.bn1 = normalization(planes, norm, num_domains, momentum=momentum)

        self.conv2 = nn.Conv2d(planes, planes, 3, 1, 1, bias=True)
        self.bn2 = normalization(planes, norm, num_domains, momentum=momentum)

        self.conv3 = nn.Conv2d(planes, planes, 3, 1, 1, bias=True)
        self.bn3 = normalization(planes, norm, num_domains, momentum=momentum)

        # 预先初始化 VSSBlock
        if use_vss:
            self.vss_block = VSSBlock(
                hidden_dim=planes,
                drop_path=0.1,
                norm_layer=partial(nn.LayerNorm, eps=1e-6),
                attn_drop_rate=0.0,
                d_state=16,
            )
        else:
            self.vss_block = None

    def forward(self, x, weights=None, layer_idx=None, domain_label=None):
        # 下采样
        if not self.first:
            x = maxpool2D(x, kernel_size=2)

        # 第一层卷积 + BN
        x = conv2d(x, self.conv1.weight, self.conv1.bias)
        if domain_label is not None:
            x, _ = self.bn1(x, domain_label)
        else:
            x = self.bn1(x)

        # 第二层卷积 + BN + ReLU
        y = conv2d(x, self.conv2.weight, self.conv2.bias)
        if domain_label is not None:
            y, _ = self.bn2(y, domain_label)
        else:
            y = self.bn2(y)
        y = relu(y)

        # 第三层卷积 + BN
        z = conv2d(y, self.conv3.weight, self.conv3.bias)
        if domain_label is not None:
            z, _ = self.bn3(z, domain_label)
        else:
            z = self.bn3(z)
        z = relu(z)

        # 使用 VSSBlock 增强特征
        if self.use_vss:
            z = z.permute(0, 2, 3, 1).contiguous()  # 转换为 (B, H, W, C)
            z = self.vss_block(z)
            z = z.permute(0, 3, 1, 2).contiguous()  # 转换回 (B, C, H, W)

        return z


class ConvU(nn.Module):
    def __init__(self, planes, norm='bn', first=False, num_domains=None, momentum=0.1, use_vss=True):
        super(ConvU, self).__init__()

        self.first = first
        self.use_vss = use_vss

        # 原有的卷积层
        if not self.first:
            self.conv1 = nn.Conv2d(2 * planes, planes, 3, 1, 1, bias=True)
            self.bn1 = normalization(planes, norm, num_domains, momentum=momentum)

        self.pool = MyUpsample2()
        self.conv2 = nn.Conv2d(planes, planes // 2, 1, 1, 0, bias=True)
        self.bn2 = normalization(planes // 2, norm, num_domains, momentum=momentum)

        self.conv3 = nn.Conv2d(planes, planes, 3, 1, 1, bias=True)
        self.bn3 = normalization(planes, norm, num_domains, momentum=momentum)

        self.relu = nn.ReLU(inplace=True)

        self.enltb = None

        # 动态初始化 VSSBlock
        self.vss_block = None
        if use_vss:
            self.vss_block = nn.ModuleDict()  # 使用 ModuleDict 动态管理 VSSBlock

    def forward(self, x, prev, weights=None, layer_idx=None, domain_label=None):
        if weights is None:
            if not self.first:
                weight_1, bias_1 = self.conv1.weight, self.conv1.bias
            weight_2, bias_2 = self.conv2.weight, self.conv2.bias
            weight_3, bias_3 = self.conv3.weight, self.conv3.bias
        else:
            if not self.first:
                weight_1, bias_1 = weights[layer_idx + '.conv1.weight'], weights[layer_idx + '.conv1.bias']
            weight_2, bias_2 = weights[layer_idx + '.conv2.weight'], weights[layer_idx + '.conv2.bias']
            weight_3, bias_3 = weights[layer_idx + '.conv3.weight'], weights[layer_idx + '.conv3.bias']

        # 第一层卷积 + BN + ReLU
        if not self.first:
            x = conv2d(x, weight_1, bias_1)
            if domain_label is not None:
                x, _ = self.bn1(x, domain_label)
            else:
                x = self.bn1(x)
            x = relu(x)

        # 上采样 + 第二层卷积 + BN + ReLU
        y = self.pool(x)
        y = conv2d(y, weight_2, bias_2, kernel_size=1, stride=1, padding=0)
        if domain_label is not None:
            y, _ = self.bn2(y, domain_label)
        else:
            y = self.bn2(y)
        y = relu(y)

        if self.enltb is None:
            H, W = prev.shape[2], prev.shape[3]
            self.enltb = ENLTB(dim=prev.shape[1], input_resolution=(H, W)).to(x.device)
        # prev = self.enltb(prev)
        # 使用 VSSBlock 处理跳跃连接特征
        # if self.use_vss:
        #     B, C, H, W = prev.shape
        #     if str(C) not in self.vss_block:  # 动态初始化 VSSBlock
        #         self.vss_block[str(C)] = VSSBlock(
        #             hidden_dim=C,
        #             drop_path=0.1,  # 可以根据需要调整
        #             norm_layer=partial(nn.LayerNorm, eps=1e-6),
        #             attn_drop_rate=0.0,
        #             d_state=16,
        #         ).to(prev.device)

        #     prev = prev.permute(0, 2, 3, 1)  # 转换为 (B, H, W, C) 以适应 VSSBlock
        #     prev = self.vss_block[str(C)](prev)
        #     prev = prev.permute(0, 3, 1, 2)  # 转换回 (B, C, H, W)
        prev = self.enltb(prev)

        # 拼接跳跃连接特征
        y = torch.cat([prev, y], 1)

        # 第三层卷积 + BN + ReLU
        y = conv2d(y, weight_3, bias_3)
        if domain_label is not None:
            y, _ = self.bn3(y, domain_label)
        else:
            y = self.bn3(y)
        y = relu(y)

        return y

# class ConvU(nn.Module):
#     def __init__(self, planes, norm='bn', first=False, num_domains=None, momentum=0.1, use_vss=True):
#         super(ConvU, self).__init__()
        
#         self.first = first
#         self.use_vss = use_vss
#         self.planes = planes
        
#         # 原有的卷积层
#         if not self.first:
#             self.conv1 = nn.Conv2d(2 * planes, planes, 3, 1, 1, bias=True)
#             self.bn1 = normalization(planes, norm, num_domains, momentum=momentum)
        
#         self.pool = MyUpsample2()
#         self.conv2 = nn.Conv2d(planes, planes // 2, 1, 1, 0, bias=True)
#         self.bn2 = normalization(planes // 2, norm, num_domains, momentum=momentum)
        
#         self.conv3 = nn.Conv2d(planes, planes, 3, 1, 1, bias=True)
#         self.bn3 = normalization(planes, norm, num_domains, momentum=momentum)
        
#         self.relu = nn.ReLU(inplace=True)
        
#         # 延迟初始化的模块
#         self.vss_block = None
#         self.enltb = None

        
#         # 初始化权重
#         for m in self.modules():
#             if isinstance(m, nn.Conv2d):
#                 nn.init.kaiming_normal_(m.weight, mode='fan_out', nonlinearity='relu')
#             elif isinstance(m, (nn.BatchNorm2d, nn.GroupNorm)):
#                 nn.init.constant_(m.weight, 1)
#                 nn.init.constant_(m.bias, 0)

#     def forward(self, x, prev, weights=None, layer_idx=None, domain_label=None):
#         # 处理权重参数（如果提供）
#         if weights is None:
#             if not self.first:
#                 weight_1, bias_1 = self.conv1.weight, self.conv1.bias
#             weight_2, bias_2 = self.conv2.weight, self.conv2.bias
#             weight_3, bias_3 = self.conv3.weight, self.conv3.bias
#         else:
#             if not self.first:
#                 weight_1, bias_1 = weights[layer_idx + '.conv1.weight'], weights[layer_idx + '.conv1.bias']
#             weight_2, bias_2 = weights[layer_idx + '.conv2.weight'], weights[layer_idx + '.conv2.bias']
#             weight_3, bias_3 = weights[layer_idx + '.conv3.weight'], weights[layer_idx + '.conv3.bias']
        
#         # 第一层卷积 + BN + ReLU（如果不是第一个）
#         if not self.first:
#             x = conv2d(x, weight_1, bias_1)
#             if domain_label is not None:
#                 x, _ = self.bn1(x, domain_label)
#             else:
#                 x = self.bn1(x)
#             x = self.relu(x)
        
#         # 上采样 + 第二层卷积 + BN + ReLU
#         y = self.pool(x)
#         y = conv2d(y, weight_2, bias_2, kernel_size=1, stride=1, padding=0)
#         if domain_label is not None:
#             y, _ = self.bn2(y, domain_label)
#         else:
#             y = self.bn2(y)
#         y = self.relu(y)
        
#         # 处理跳跃连接特征
#         # 1. VSSBlock处理（如果启用）
#         if self.use_vss:
#             B, C, H, W = prev.shape
            
#             # 延迟初始化VSSBlock（确保通道数匹配）
#             if self.vss_block is None:
#                 self.vss_block = VSSBlock(
#                     hidden_dim=C,  # 使用实际输入通道数
#                     drop_path=0.1,
#                     norm_layer=partial(nn.LayerNorm, eps=1e-6),
#                     attn_drop_rate=0.0,
#                     d_state=16,
#                 ).to(prev.device)
            
#             # 维度转换处理
#             prev = prev.permute(0, 2, 3, 1).contiguous()  # (B, H, W, C)
#             prev = self.vss_block(prev)
#             prev = prev.permute(0, 3, 1, 2).contiguous()  # (B, C, H, W)
        
#         # 2. ENLTB处理
#         if self.enltb is None:
#             self.enltb = ENLTB(
#                 dim=prev.shape[1], 
#                 input_resolution=(prev.shape[2], prev.shape[3])
#             ).to(prev.device)
#         prev = self.enltb(prev)
        
#         # 拼接跳跃连接特征
#         y = torch.cat([prev, y], 1)
        
#         # 第三层卷积 + BN + ReLU
#         y = conv2d(y, weight_3, bias_3)
#         if domain_label is not None:
#             y, _ = self.bn3(y, domain_label)
#         else:
#             y = self.bn3(y)
#         y = self.relu(y)
        
#         return y

class Unet2D(nn.Module):
    def __init__(self, c=1, n=16, norm='bn', num_classes=2, num_domains=2, momentum=0.1, use_vss=True):
        super(Unet2D, self).__init__()
        self.num = num_classes
        # 编码器
        self.convd1 = ConvD(c, n, norm, first=True, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convd2 = ConvD(n, 2 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convd3 = ConvD(2 * n, 4 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convd4 = ConvD(4 * n, 8 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convd5 = ConvD(8 * n, 16 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)

        # 解码器
        self.convu4 = ConvU(16 * n, norm, first=True, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convu3 = ConvU(8 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convu2 = ConvU(4 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)
        self.convu1 = ConvU(2 * n, norm, num_domains=num_domains, momentum=momentum, use_vss=use_vss)

        # 最终输出层
        self.seg1 = nn.Conv2d(2 * n, num_classes, 1)


        # 初始化权重
        for m in self.modules():
            if isinstance(m, nn.Conv2d):
                nn.init.kaiming_normal_(m.weight, mode='fan_out', nonlinearity='relu')
            elif isinstance(m, nn.BatchNorm2d) or isinstance(m, nn.GroupNorm):
                nn.init.constant_(m.weight, 1)
                nn.init.constant_(m.bias, 0)

    def forward(self, x, weights=None, domain_label=None):
        if weights is None:
            x1 = self.convd1(x, domain_label=domain_label)
            x2 = self.convd2(x1, domain_label=domain_label)
            x3 = self.convd3(x2, domain_label=domain_label)
            x4 = self.convd4(x3, domain_label=domain_label)
            x5 = self.convd5(x4, domain_label=domain_label)

            y4 = self.convu4(x5, x4, domain_label=domain_label)
            y3 = self.convu3(y4, x3, domain_label=domain_label)
            y2 = self.convu2(y3, x2, domain_label=domain_label)
            y1 = self.convu1(y2, x1, domain_label=domain_label)

            y1_pred = conv2d(y1, self.seg1.weight, self.seg1.bias, kernel_size=None, stride=1, padding=0)
        else:
            x1 = self.convd1(x, weights=weights, layer_idx='module.convd1', domain_label=domain_label)
            x2 = self.convd2(x1, weights=weights, layer_idx='module.convd2', domain_label=domain_label)
            x3 = self.convd3(x2, weights=weights, layer_idx='module.convd3', domain_label=domain_label)
            x4 = self.convd4(x3, weights=weights, layer_idx='module.convd4', domain_label=domain_label)
            x5 = self.convd5(x4, weights=weights, layer_idx='module.convd5', domain_label=domain_label)

            y4 = self.convu4(x5, x4, weights=weights, layer_idx='module.convu4', domain_label=domain_label)
            y3 = self.convu3(y4, x3, weights=weights, layer_idx='module.convu3', domain_label=domain_label)
            y2 = self.convu2(y3, x2, weights=weights, layer_idx='module.convu2', domain_label=domain_label)
            y1 = self.convu1(y2, x1, weights=weights, layer_idx='module.convu1', domain_label=domain_label)

            y1_pred = conv2d(y1, weights['module.seg1.weight'], weights['module.seg1.bias'], kernel_size=None, stride=1, padding=0)

        # predictions = torch.sigmoid(input=y1_pred)
        # predictions = torch.softmax(input=y1_pred, dim=1)
        predictions = y1_pred
        return predictions